#include "run.h"

#include <string.h>

#include "allocation.h"
#include "compare.h"
#include "files.h"
#include "loaded.h"
#include "prepared.h"

/** Something a line was answered that is let go at the end of the run, the last answered first. */
typedef struct held_answer {
    struct held_answer *next;
    const prepared_call *call;
    /** The answer among the call's parameters that a release frees, for a struct or a value. */
    size_t answer;
    /** The name standing for a handle, or NULL for a struct. */
    kept_name *name;
    const char *release;
} held_answer;

typedef struct running {
    prepared_file *file;
    arena *from;
    FILE *out;
    FILE *errors;
    held_answer *held;
    /** What is wrong with the call being run. */
    written_text told;
    size_t faults;
} running;

/* Telling. */

static void add_fault(running *state, const char *subject, const char *what) {
    written_put(&state->told, "%s`%s` %s", state->told.length == 0 ? "" : "; ", subject, what);
}

/** Once memory ran out the run only lets go of what it holds, and what it finds then says nothing of the library. */
static void tell_faults(running *state, const call_line *line) {
    state->from->failed |= state->told.failed;
    if (state->told.length > 0 && !state->from->failed) {
        fprintf(state->errors, "line %lu: %s %s: %s\n", (unsigned long)line->number, line->target, line->operation,
                state->told.bytes);
        state->faults++;
    }
    written_release(&state->told);
    memset(&state->told, 0, sizeof state->told);
}

/* Calling. */

static const void *definition_of(const prepared_call *call) {
    return call->through != NULL ? call->through->value : call->table->definition;
}

static int invoke(running *state, const prepared_call *call, size_t operation, void **arguments,
                  weivel_status *answered) {
    weivel_status status = weivel_standard_calls_invoke(call->table->calls, definition_of(call), operation, arguments,
                                                        answered);
    state->from->failed |= status == WEIVEL_STATUS_OUT_OF_MEMORY;
    if (status == WEIVEL_STATUS_REFUSED) {
        add_fault(state, call->table->description->operations[operation].name, "is not offered by the table");
    }
    return status == WEIVEL_STATUS_OK;
}

static void release_one(running *state, const prepared_call *call, const char *release, void *pointer) {
    void *arguments[] = {&pointer};
    weivel_status answered;
    size_t operation = operation_named(call->table->description, release);
    call->table->operations[operation].is_called = 1;
    invoke(state, call, operation, arguments, &answered);
}

/** Frees a struct as a careful caller and a careless one do: once, once more when it is empty, and with NULL. */
static void release_struct(running *state, const prepared_call *call, size_t at, const char *release) {
    const weivel_standard_described_type *type = call_frame_struct(&call->given, at);
    void *base = call->given.handed[at];
    release_one(state, call, release, base);
    if (!struct_is_kept_within(type, base, call->given.age)) {
        add_fault(state, release, "wrote past the `size` the caller set");
    } else if (!struct_is_empty(type, base, call->given.age)) {
        add_fault(state, release, "left the struct filled, or changed its `size`, which is the caller's");
    } else {
        release_one(state, call, release, base);
        release_one(state, call, release, NULL);
    }
}

/* What an answer holds. */

typedef struct answer_walk {
    running *state;
    const prepared_call *call;
    /** Whether a kept name stands for something in the answer walked. */
    int is_kept;
    /** Whether the answer is walked for the first time, so what is wrong with it is told once. */
    int is_first;
} answer_walk;

typedef void (*visit_field)(answer_walk *walk, const field *visited, const weivel_json_value *json);

static void walk_field(answer_walk *walk, const field_list *fields, const field *walked, const weivel_json_value *json,
                       visit_field visit);

static void walk_struct(answer_walk *walk, const field_list *fields, const field *holder, void *base,
                        const weivel_json_value *json, visit_field visit) {
    const weivel_standard_described_type *type = type_named(fields->description, holder->type);
    uint32_t size = (uint32_t)type->size;
    field_list members;
    size_t at;
    if (base == NULL || !fields_of_struct(walk->state->from, fields->description, type, base, CALLER_TODAY, &members)) {
        return;
    }
    if (struct_is_sized(type)) {
        memcpy(&size, base, sizeof size);
    }
    for (at = 0; at < members.count; at++) {
        if (type->members[at].offset + type->members[at].size <= size) {
            walk_field(walk, &members, &members.fields[at], weivel_json_object_get(json, members.fields[at].name),
                       visit);
        }
    }
}

/** A count no memory could hold is told, and its list left alone. */
static int counts_too_far(answer_walk *walk, const field_list *fields, const field *walked) {
    size_t size = walked->kind == WEIVEL_STANDARD_DESCRIBED_ARRAY
                      ? element_size(fields->description, walked->element, walked->type)
                      : 1;
    if (walked->count == NULL || field_count_of(fields, walked) <= SIZE_MAX / 2 / size) {
        return 0;
    }
    if (walk->is_first) {
        add_fault(walk->state, walked->name, "counts more items than any memory holds");
    }
    return 1;
}

static void walk_list(answer_walk *walk, const field_list *fields, const field *walked, const weivel_json_value *json,
                      visit_field visit) {
    size_t count = field_count_of(fields, walked);
    size_t size = element_size(fields->description, walked->element, walked->type);
    unsigned char *items;
    size_t at;
    memcpy(&items, walked->place, sizeof items);
    for (at = 0; items != NULL && at < count; at++) {
        walk_struct(walk, fields, walked, items + at * size, weivel_json_array_at(json, at), visit);
    }
}

/** Visits every handle and table the answer reaches, with what the line says of it. */
static void walk_field(answer_walk *walk, const field_list *fields, const field *walked, const weivel_json_value *json,
                       visit_field visit) {
    void *pointer;
    if (counts_too_far(walk, fields, walked)) {
        return;
    }
    if (walked->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE || walked->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION) {
        visit(walk, walked, json);
    } else if (walked->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        walk_struct(walk, fields, walked, walked->place, json, visit);
    } else if (walked->element == WEIVEL_STANDARD_DESCRIBED_STRUCT &&
               type_leads_to_a_reference(walk->state->from, fields->description, walked->type)) {
        if (walked->kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) {
            walk_list(walk, fields, walked, json, visit);
        } else {
            memcpy(&pointer, walked->place, sizeof pointer);
            walk_struct(walk, fields, walked, pointer, json, visit);
        }
    }
}

static void let_go(running *state, const held_answer *held) {
    if (held->name == NULL) {
        release_struct(state, held->call, held->answer, held->release);
    } else if (held->name->value != NULL) {
        release_one(state, held->call, held->release, held->name->value);
    }
}

/** What cannot be held for want of memory is let go at once, so the library keeps nothing. */
static void hold(running *state, const held_answer *asked) {
    held_answer *held = arena_take(state->from, 1, sizeof *held);
    if (held == NULL) {
        let_go(state, asked);
        return;
    }
    *held = *asked;
    held->next = state->held;
    state->held = held;
}

static void find_kept(answer_walk *walk, const field *visited, const weivel_json_value *json) {
    (void)visited;
    walk->is_kept |= weivel_json_as_string(json) != NULL;
}

/** A handle a name stands for waits for the end, and any other is let go at once. */
static void take_reference(answer_walk *walk, const field *visited, const weivel_json_value *json) {
    const char *text = weivel_json_as_string(json);
    kept_name *name = text == NULL ? NULL : name_kept(walk->state->file->names, text);
    void *pointer;
    memcpy(&pointer, visited->place, sizeof pointer);
    if (name != NULL) {
        name->value = pointer;
    }
    if (pointer == NULL || visited->release == NULL) {
        return;
    }
    if (name != NULL) {
        held_answer held = {NULL, walk->call, 0, name, visited->release};
        hold(walk->state, &held);
    } else {
        release_one(walk->state, walk->call, visited->release, pointer);
    }
}

/** A struct holding what a name stands for lives as long as the name, so it is held before what it holds. */
static void take_answer(running *state, const prepared_call *call, size_t at, const weivel_json_value *answers,
                        int is_miscounted) {
    const field *answer = &call->given.fields.fields[at];
    const weivel_json_value *json = weivel_json_object_get(answers, answer->name);
    answer_walk walk = {state, call, 0, 1};
    int is_struct = call_frame_struct(&call->given, at) != NULL;
    if (call->given.handed[at] == NULL) {
        return;
    }
    if (is_struct && !struct_is_kept_within(call_frame_struct(&call->given, at), call->given.handed[at],
                                            call->given.age)) {
        add_fault(state, answer->name, "was written past the `size` the caller set");
        return;
    }
    if (is_miscounted) {
        if (is_struct && answer->release != NULL) {
            release_struct(state, call, at, answer->release);
        }
        return;
    }
    walk_field(&walk, &call->given.fields, answer, json, find_kept);
    walk.is_first = 0;
    if (is_struct && answer->release != NULL && walk.is_kept) {
        held_answer held = {NULL, call, at, NULL, answer->release};
        hold(state, &held);
    }
    walk_field(&walk, &call->given.fields, answer, json, take_reference);
    if (is_struct && answer->release != NULL && !walk.is_kept) {
        release_struct(state, call, at, answer->release);
    }
}

/* One line. */

static int is_filled_by(const field *answer, weivel_status status) {
    return (answer->role == WEIVEL_STANDARD_DESCRIBED_ANSWER && status == WEIVEL_STATUS_OK) ||
           (answer->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL && status == WEIVEL_STATUS_REFUSED);
}

static const char *refusal_detail(const prepared_call *call) {
    size_t at;
    for (at = 0; at < call->given.fields.count; at++) {
        const field *refusal = &call->given.fields.fields[at];
        if (refusal->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL && call->given.handed[at] != NULL) {
            const weivel_standard_described_type *type = call_frame_struct(&call->given, at);
            size_t member;
            for (member = 0; member < type->member_count; member++) {
                if (strcmp(type->members[member].name, "detail") == 0) {
                    const char *detail;
                    memcpy(&detail, (unsigned char *)call->given.handed[at] + type->members[member].offset,
                           sizeof detail);
                    return detail;
                }
            }
        }
    }
    return NULL;
}

static void tell_status(running *state, const prepared_call *call, weivel_status answered) {
    const char *detail = answered == WEIVEL_STATUS_REFUSED ? refusal_detail(call) : NULL;
    written_put(&state->told, "answered %s, and %s was expected%s%s", call_status_word(answered),
                call_status_word(call->line->status), detail == NULL ? "" : ": ", detail == NULL ? "" : detail);
}

/** Compares, then lets go of all the line was answered and nothing stands for. */
static void take_answers(running *state, const prepared_call *call, weivel_status answered) {
    comparing comparing = {state->from, &state->told, call->given.age, 0, 0};
    size_t at;
    if (answered == call->line->status && call->line->answers != NULL) {
        compare_fields(&comparing, &call->given.fields, &call->expected.fields, call->line->answers, "");
        if (answered == WEIVEL_STATUS_OK) {
            covered_note(state->from, call->table, call->operation, &call->given.fields, call->line->answers);
            call->table->operations[call->operation].is_compared |= comparing.compared > 0;
        }
    } else if (answered != call->line->status) {
        tell_status(state, call, answered);
    }
    for (at = 0; at < call->given.fields.count; at++) {
        const field *answer = &call->given.fields.fields[at];
        if (answer->role == WEIVEL_STANDARD_DESCRIBED_INPUT) {
            continue;
        }
        if (is_filled_by(answer, answered)) {
            take_answer(state, call, at, answered == call->line->status ? call->line->answers : NULL,
                        comparing.is_miscounted);
        } else if (!call_frame_is_untouched(&call->given, at)) {
            add_fault(state, answer->name, answer->role == WEIVEL_STANDARD_DESCRIBED_ANSWER
                                               ? "was filled, and an answer is filled on ok alone"
                                               : "was filled, and a refusal is filled on refused alone");
        }
    }
}

/** Puts each kept name where the call takes it; 0 when the line that gives one did not. */
static int put_names(running *state, const prepared_call *call) {
    const name_use *use;
    if (definition_of(call) == NULL) {
        add_fault(state, call->through->name, "was not given by its line, so nothing was called");
        return 0;
    }
    for (use = call->uses; use != NULL; use = use->next) {
        if (use->name->value == NULL) {
            add_fault(state, use->name->name, "was not given by its line, so nothing was called");
            return 0;
        }
        *use->place = use->name->value;
    }
    return 1;
}

static void end_names(const prepared_call *call) {
    const name_use *use;
    for (use = call->uses; call->line->is_nothing && use != NULL; use = use->next) {
        use->name->value = NULL;
    }
}

/** The line is printed before its call, so when the library ends the program its last line is the one that did. */
static void run_call(running *state, const prepared_call *call) {
    weivel_status answered = WEIVEL_STATUS_OK;
    fprintf(state->out, "line %lu: %s %s\n", (unsigned long)call->line->number, call->line->target,
            call->line->operation);
    fflush(state->out);
    if (put_names(state, call) && invoke(state, call, call->operation, call->given.arguments, &answered)) {
        heard_tables_end_call(call->tables, &state->told);
        take_answers(state, call, answered);
        end_names(call);
    }
    tell_faults(state, call->line);
}

/* The whole file. */

static void release_held(running *state) {
    const held_answer *held;
    for (held = state->held; held != NULL; held = held->next) {
        let_go(state, held);
        tell_faults(state, held->call->line);
    }
}

static void end_tables(running *state) {
    const prepared_call *call;
    for (call = state->file->calls; call != NULL; call = call->next) {
        heard_tables_release(call->tables, &state->told);
        tell_faults(state, call->line);
    }
}

static void tell_left_out(running *state, caller_age age) {
    written_text left_out = {NULL, 0, 0, 0};
    if (state->file->calls == NULL) {
        written_put(&left_out, "no line calls anything, so nothing was tested. Fix: write a line for each operation\n");
    }
    covered_finish(state->file->tables, age, &left_out, state->out);
    state->from->failed |= left_out.failed;
    if (left_out.length > 0 && !state->from->failed) {
        fputs(left_out.bytes, state->errors);
        state->faults++;
    }
    written_release(&left_out);
}

static void print_end(const running *state, caller_age age, size_t called, size_t skipped) {
    fprintf(state->out, "%lu calls, %lu lines with a fault\n", (unsigned long)called, (unsigned long)state->faults);
    if (age == CALLER_TODAY) {
        fprintf(state->out, "Run the file again with `--caller older` and `--caller newer`, which stand for programs "
                            "built before and after this library.\n");
    } else if (age == CALLER_OLDER && !covered_has_grown(state->file->tables)) {
        fprintf(state->out, "Nothing has grown yet, so an older caller is today's and this run proves no more.\n");
    } else if (age == CALLER_OLDER) {
        fprintf(state->out, "%lu lines skipped, since they give or call what an older caller does not know%s\n",
                (unsigned long)skipped,
                skipped > 0 && state->faults > 0 ? ". Put them last when a line after them needs what they do" : "");
    }
}

static calls_outcome run_file(prepared_file *file, caller_age age, arena *from, const apart_streams *streams) {
    running state = {file, from, streams->told, streams->faults, NULL, {NULL, 0, 0, 0}, 0};
    const prepared_call *call;
    size_t called = 0;
    size_t skipped = 0;
    for (call = file->calls; call != NULL && !from->failed; call = call->next) {
        if (call->is_skipped) {
            skipped++;
        } else {
            called++;
            run_call(&state, call);
        }
    }
    release_held(&state);
    end_tables(&state);
    tell_left_out(&state, age);
    print_end(&state, age, called, skipped);
    return from->failed ? CALLS_UNREADABLE : state.faults > 0 ? CALLS_DIFFER : CALLS_AGREE;
}

static const void *carried_table(void *context, const weivel_standard_contract *contract) {
    const carried_library *carried = context;
    return ((const void *(*)(void))loaded_symbol(carried->module, contract->answered_by))();
}

static int read_file(const char *path, arena *from, call_lines *lines, written_text *why) {
    char *bytes = NULL;
    size_t length = 0;
    int is_read;
    weivel_standard_files_outcome outcome = weivel_standard_files_read(path, &bytes, &length);
    if (outcome == WEIVEL_STANDARD_FILES_OUT_OF_MEMORY) {
        from->failed = 1;
        return 0;
    }
    if (outcome != WEIVEL_STANDARD_FILES_DONE) {
        written_put(why, "it cannot be read. Fix: name a file of calls of at most 1 MiB");
        return 0;
    }
    is_read = call_lines_read(bytes, length, from, lines, why);
    weivel_standard_memory_release(bytes);
    return is_read;
}

static void free_unused_tables(const prepared_file *file) {
    written_text told = {NULL, 0, 0, 0};
    const prepared_call *call;
    for (call = file->calls; call != NULL; call = call->next) {
        heard_tables_release(call->tables, &told);
    }
    written_release(&told);
}

calls_outcome library_call(const carried_library *carried, const char *path, caller_age age,
                           const apart_streams *streams, written_text *why) {
    prepared_source source = {carried->contracts, carried_table, (void *)carried};
    prepared_file file = {NULL, NULL, NULL};
    call_lines lines = {0, NULL, NULL};
    arena from = {NULL, 0};
    calls_outcome outcome = CALLS_UNREADABLE;
    if (read_file(path, &from, &lines, why) && prepare_calls(&source, &lines, age, &from, &file, why)) {
        outcome = run_file(&file, age, &from, streams);
    } else {
        free_unused_tables(&file);
    }
    why->failed |= from.failed;
    covered_release(file.tables);
    call_lines_release(&lines);
    arena_release(&from);
    return outcome;
}
