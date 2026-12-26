#include "heard.h"

#include <string.h>

#include "compare.h"
#include "lines.h"
#include "lock.h"

typedef struct heard_step {
    size_t operation;
    field_list expected;
    const weivel_json_value *arguments;
    const char *path;
    weivel_status answer;
} heard_step;

struct heard_table {
    heard_table *next;
    const weivel_standard_description *description;
    const char *path;
    size_t line;
    caller_age age;
    heard_step *steps;
    size_t count;
    /** Held for all below, since a library may call a table from any thread. */
    weivel_standard_lock *lock;
    size_t heard;
    int is_over;
    arena from;
    written_text told;
    weivel_standard_closures *closures;
};

/* Hearing a call. */

static void tell_unexpected(heard_table *table, const char *operation) {
    written_put(&table->told, "%s`%s` heard `%s` ", table->told.length == 0 ? "" : "; ", table->path, operation);
    if (table->is_over) {
        written_put(&table->told, "after the call of line %lu had returned, which a calls file cannot expect",
                    (unsigned long)table->line);
    } else if (table->heard == table->count) {
        written_put(&table->told, "after the last call it expects");
    } else {
        written_put(&table->told, "where it expects `%s`",
                    table->description->operations[table->steps[table->heard].operation].name);
    }
}

static weivel_status hear_locked(heard_table *table, size_t operation, void **arguments) {
    const heard_step *step = table->heard < table->count ? &table->steps[table->heard] : NULL;
    comparing state = {&table->from, &table->told, table->age, 0, 0};
    field_list answered;
    if (table->is_over || step == NULL || step->operation != operation) {
        tell_unexpected(table, table->description->operations[operation].name);
        return WEIVEL_STATUS_REFUSED;
    }
    table->heard++;
    if (fields_of_parameters(&table->from, table->description, &table->description->operations[operation], arguments,
                             &answered)) {
        compare_fields(&state, &answered, &step->expected, step->arguments, step->path);
    }
    return step->answer;
}

static weivel_status hear(void *context, size_t operation, void **arguments) {
    heard_table *table = context;
    weivel_status answer;
    weivel_standard_lock_acquire(table->lock);
    answer = hear_locked(table, operation, arguments);
    weivel_standard_lock_release(table->lock);
    return answer;
}

/* Making a table. */

/** An operation a table is asked for more than a status of cannot be written as a call it hears. */
static int only_takes(const weivel_standard_described_operation *operation) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        if (operation->parameters[at].role != WEIVEL_STANDARD_DESCRIBED_INPUT) {
            return 0;
        }
    }
    return 1;
}

static int read_answer(giving *state, const weivel_json_value *value, const char *path, weivel_status *answer) {
    const char *word = weivel_json_as_string(value);
    for (*answer = WEIVEL_STATUS_OK; *answer <= WEIVEL_STATUS_OUTCOME_UNKNOWN;
         *answer = (weivel_status)(*answer + 1)) {
        if (word != NULL && strcmp(word, call_status_word(*answer)) == 0) {
            return 1;
        }
    }
    return give_refuse(state, path, "answers no status", 
                       "write ok, none, malformed, refused, out-of-memory or outcome-unknown");
}

/** Room for each argument, turned from the JSON as what a line expects is. */
static int expect_arguments(giving *state, heard_table *table, heard_step *step) {
    const weivel_standard_described_operation *operation = &table->description->operations[step->operation];
    int was_expected = state->is_expected;
    void **places = arena_take(state->from, operation->parameter_count, sizeof *places);
    kept_name *names = *state->names;
    size_t at;
    int is_given;
    for (at = 0; places != NULL && at + 1 < operation->parameter_count; at++) {
        places[at] = arena_take(state->from, 2, sizeof(uint64_t));
    }
    if (state->from->failed ||
        !fields_of_parameters(state->from, table->description, operation, places, &step->expected)) {
        return 0;
    }
    for (at = 0; at < step->expected.count; at++) {
        step->expected.fields[at].role = 0;
    }
    state->is_expected = 1;
    is_given = give_fields(state, &step->expected, step->arguments, step->path);
    state->is_expected = was_expected;
    if (is_given && *state->names != names) {
        return give_refuse(state, step->path, "keeps a name",
                           "keep handles and tables a call answers, not those a table hears");
    }
    return is_given;
}

static int read_step(giving *state, heard_table *table, const weivel_json_value *call, heard_step *step) {
    const char *name = weivel_json_object_key_at(call, 0);
    const weivel_json_value *answer = weivel_json_object_get(call, "answers");
    size_t size = weivel_json_object_size(call);
    step->operation = operation_named(table->description, name);
    step->arguments = weivel_json_object_value_at(call, 0);
    if (step->operation == table->description->operation_count ||
        weivel_json_kind_of(step->arguments) != WEIVEL_JSON_OBJECT || size != (answer == NULL ? 1u : 2u)) {
        return give_refuse(state, step->path, "is no call the table hears",
                           "write {\"operation\": {arguments}}, and after it \"answers\": \"status\" for another than ok");
    }
    step->path = arena_join(state->from, step->path, name);
    if (!only_takes(&table->description->operations[step->operation])) {
        return give_refuse(state, step->path, "has answers of its own, which a calls file cannot give",
                           "say in an `uncalled` line why the operation taking the table is not called");
    }
    return (answer == NULL || read_answer(state, answer, step->path, &step->answer)) &&
           expect_arguments(state, table, step);
}

/** An older caller's table ends before what came later, so a library must not call it, and it expects no such call. */
static int is_known(const weivel_standard_description *description, size_t operation, caller_age age) {
    return age != CALLER_OLDER || description->operations[operation].offset <
                                      type_named(description, description->definition)->first_shape;
}

/** The table as a caller of the age has it: a copy, since the one the closures stand in is always today's. */
static int copy_for_the_age(giving *state, const weivel_standard_description *description, const void *made,
                            void *place) {
    const weivel_standard_described_type *type = type_named(description, description->definition);
    size_t held = struct_held(type, state->age);
    uint32_t size = (uint32_t)held;
    unsigned char *copy = struct_empty(state->from, type, state->age);
    if (copy != NULL) {
        memcpy(copy, made, held < type->size ? held : type->size);
        memcpy(copy, &size, sizeof size);
        memcpy(place, &copy, sizeof copy);
    }
    return copy != NULL;
}

int heard_table_make(giving *state, const weivel_standard_description *description, const weivel_json_value *calls,
                     const char *path, void *place) {
    heard_table *table = arena_take(state->from, 1, sizeof *table);
    const void *made = NULL;
    weivel_status status;
    size_t at;
    if (table == NULL) {
        return 0;
    }
    table->next = state->tables;
    state->tables = table;
    table->description = description;
    table->path = path;
    table->line = state->line;
    table->age = state->age;
    table->steps = arena_take(state->from, weivel_json_array_length(calls), sizeof *table->steps);
    for (at = 0; table->steps != NULL && at < weivel_json_array_length(calls); at++) {
        heard_step *step = &table->steps[table->count];
        step->path = arena_item(state->from, path, at);
        if (!read_step(state, table, weivel_json_array_at(calls, at), step)) {
            return 0;
        }
        table->count += (size_t)is_known(description, step->operation, state->age);
    }
    table->lock = weivel_standard_lock_create();
    status = table->lock == NULL
                 ? WEIVEL_STATUS_OUT_OF_MEMORY
                 : weivel_standard_closures_make(description, hear, table, NULL, &table->closures, &made);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        state->from->failed = 1;
        return 0;
    }
    return status == WEIVEL_STATUS_OK ? copy_for_the_age(state, description, made, place)
                                      : give_refuse(state, path, "cannot be made on this system, which forbids "
                                                                 "functions made while a program runs",
                                                    "allow this program executable memory");
}

/* After the call. */

static void move_told(heard_table *table, written_text *told) {
    if (table->told.length > 0) {
        written_put(told, "%s%s", told->length == 0 ? "" : "; ", table->told.bytes);
    }
    told->failed |= table->told.failed || table->from.failed;
    written_release(&table->told);
    memset(&table->told, 0, sizeof table->told);
}

void heard_tables_end_call(heard_table *tables, written_text *told) {
    for (; tables != NULL; tables = tables->next) {
        weivel_standard_lock_acquire(tables->lock);
        tables->is_over = 1;
        if (tables->heard < tables->count) {
            written_put(&tables->told, "%s`%s` was never called", tables->told.length == 0 ? "" : "; ",
                        tables->steps[tables->heard].path);
        }
        move_told(tables, told);
        weivel_standard_lock_release(tables->lock);
    }
}

int heard_tables_release(heard_table *tables, written_text *told) {
    size_t before = told->length;
    for (; tables != NULL; tables = tables->next) {
        weivel_standard_closures_release(tables->closures);
        move_told(tables, told);
        arena_release(&tables->from);
        if (tables->lock != NULL) {
            weivel_standard_lock_destroy(tables->lock);
        }
    }
    return told->length > before;
}
