#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "called.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define CALLED_API __declspec(dllexport)
#else
#define CALLED_API __attribute__((visibility("default")))
#endif

#define FIRST_SHAPE(type, last) (offsetof(type, last) + sizeof(((type *)0)->last))

/** The text of called.contracts, whose source the build writes. */
extern const char *called_text(void);

CALLED_API const char *called_contracts(void);
CALLED_API const void *called_table_of(void);

struct called_shelf {
    called_reader reader;
    int is_open;
};

/** Every shelf ever made, so one released twice, or never, is seen and not a crash. */
#define MOST_SHELVES 64u

static called_shelf shelves[MOST_SHELVES];
static size_t shelf_count;

/** Whether the test asked for this fault by CALLED_FAULT. */
static int has_fault(const char *name) {
    const char *asked = getenv("CALLED_FAULT");
    return asked != NULL && strcmp(asked, name) == 0;
}

static uint64_t open_shelves(void) {
    uint64_t open = 0;
    size_t at;
    for (at = 0; at < shelf_count && at < MOST_SHELVES; at++) {
        open += (uint64_t)shelves[at].is_open;
    }
    return open;
}

static weivel_status count_open(void *context, uint64_t *count) {
    (void)context;
    *count = open_shelves();
    return WEIVEL_STATUS_OK;
}

static called_shelf *make_shelf(void) {
    called_shelf *made = &shelves[shelf_count++ % MOST_SHELVES];
    made->reader.size = (uint32_t)sizeof made->reader;
    made->reader.context = made;
    made->reader.count = count_open;
    made->is_open = 1;
    return made;
}

static size_t size_of(const void *callers) {
    uint32_t size;
    memcpy(&size, callers, sizeof size);
    return size;
}

static void write_sized(void *callers, const void *own, size_t own_size) {
    size_t held = has_fault("writes-past-the-size") ? own_size : size_of(callers);
    size_t shared = held < own_size ? held : own_size;
    size_t begin = has_fault("changes-the-size") ? 0 : sizeof(uint32_t);
    memcpy((char *)callers + begin, (const char *)own + begin, shared - begin);
    memset((char *)callers + shared, 0, held - shared);
}

static weivel_status refuse(called_refusal *refusal) {
    called_refusal own = {(uint32_t)sizeof own, "the book weighs nothing", "hand in a heavier book"};
    if (refusal != NULL) {
        write_sized(refusal, &own, sizeof own);
    }
    return WEIVEL_STATUS_REFUSED;
}

/** Answers the book it was handed, its texts and arrays still the caller's, and a shelf holding it. */
static weivel_status shelve(void *context, const called_book *book, called_shelved *answer, called_refusal *refusal) {
    called_shelved own;
    size_t held;
    (void)context;
    if (book == NULL || answer == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    memset(&own, 0, sizeof own);
    held = size_of(book);
    memcpy(&own.book, book, held < sizeof own.book ? held : sizeof own.book);
    if (own.book.weight == 0) {
        if (has_fault("fills-a-refused-answer")) {
            write_sized(answer, &own, sizeof own);
        }
        return refuse(refusal);
    }
    own.size = (uint32_t)sizeof own;
    own.shelf = make_shelf();
    own.storage = malloc(1);
    if (has_fault("says-a-small-size")) {
        own.book.size = 0;
        own.book.weight = 99;
    }
    if (has_fault("counts-too-far")) {
        own.book.place_count = SIZE_MAX;
    }
    if (has_fault("counts-too-far-unnamed")) {
        own.book.author_count = SIZE_MAX;
    }
    write_sized(answer, &own, sizeof own);
    return WEIVEL_STATUS_OK;
}

static weivel_status open_shelf(void *context, called_shelf **shelf) {
    (void)context;
    *shelf = has_fault("answers-no-shelf") ? NULL : make_shelf();
    return WEIVEL_STATUS_OK;
}

static weivel_status living(void *context, const called_shelf *shelf, uint64_t *count) {
    (void)context;
    if (shelf == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    *count = open_shelves();
    return WEIVEL_STATUS_OK;
}

static weivel_status read_shelf(void *context, const called_shelf *shelf, const called_reader **reader) {
    (void)context;
    *reader = &shelf->reader;
    return WEIVEL_STATUS_OK;
}

/* Values: a copy of each node, all in one block, so the release frees one. */

typedef struct copying {
    unsigned char *at;
} copying;

static size_t bytes_of(const weivel_standard_value *value) {
    size_t bytes = value->text == NULL ? 0 : (value->length + 8) / 8 * 8;
    size_t at;
    for (at = 0; at < value->count; at++) {
        bytes += value->items != NULL ? sizeof *value->items + bytes_of(&value->items[at])
                                      : sizeof *value->entries + (value->entries[at].key_length + 8) / 8 * 8 +
                                            bytes_of(&value->entries[at].value);
    }
    return bytes;
}

static void *take(copying *state, const void *from, size_t bytes, size_t room) {
    void *taken = state->at;
    memcpy(taken, from, bytes);
    state->at += (room + 7) / 8 * 8;
    return taken;
}

static void copy_children(copying *state, weivel_standard_value *value) {
    size_t at;
    if (value->text != NULL) {
        value->text = take(state, value->text, value->length, value->length + 1);
    }
    if (value->count > 0 && value->items != NULL) {
        weivel_standard_value *items = take(state, value->items, value->count * sizeof *items,
                                            value->count * sizeof *items);
        value->items = items;
        for (at = 0; at < value->count; at++) {
            copy_children(state, &items[at]);
        }
    } else if (value->count > 0) {
        weivel_standard_entry *entries = take(state, value->entries, value->count * sizeof *entries,
                                              value->count * sizeof *entries);
        value->entries = entries;
        for (at = 0; at < value->count; at++) {
            entries[at].key = take(state, entries[at].key, entries[at].key_length, entries[at].key_length + 1);
            copy_children(state, &entries[at].value);
        }
    }
}

static weivel_status echo(void *context, const weivel_standard_value *value, weivel_standard_value_tree *answer) {
    weivel_standard_value_tree own;
    copying state;
    (void)context;
    if (answer == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (value == NULL) {
        return WEIVEL_STATUS_NONE;
    }
    memset(&own, 0, sizeof own);
    own.root = *value;
    own.storage = calloc(1, bytes_of(value) + 8);
    if (own.storage == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    state.at = own.storage;
    copy_children(&state, &own.root);
    write_sized(answer, &own, sizeof own);
    return WEIVEL_STATUS_OK;
}

static weivel_status judge(void *context, const called_judge *asked) {
    (void)context;
    return asked == NULL ? WEIVEL_STATUS_NONE : WEIVEL_STATUS_OK;
}

static void release_shelved(void *context, called_shelved *answer) {
    static const called_shelved EMPTY = {0};
    called_shelved own;
    (void)context;
    if (answer == NULL || has_fault("frees-nothing")) {
        return;
    }
    memcpy(&own, answer, FIRST_SHAPE(called_shelved, storage));
    free(own.storage);
    write_sized(answer, &EMPTY, sizeof EMPTY);
}

static void release_shelf(void *context, called_shelf *shelf) {
    (void)context;
    if (!shelf->is_open) {
        _Exit(9);
    }
    shelf->is_open = 0;
}

static void release_tree(void *context, weivel_standard_value_tree *answer) {
    static const weivel_standard_value_tree EMPTY = {0};
    (void)context;
    if (answer != NULL) {
        free(answer->storage);
        write_sized(answer, &EMPTY, sizeof EMPTY);
    }
}

static void release_refusal(void *context, called_refusal *refusal) {
    static const called_refusal EMPTY = {0, NULL, NULL};
    (void)context;
    if (refusal != NULL) {
        write_sized(refusal, &EMPTY, sizeof EMPTY);
    }
}

static weivel_status later(void *context, uint32_t *answer) {
    (void)context;
    if (has_fault("ends-the-program")) {
        _Exit(9);
    }
    if (has_fault("exits-well")) {
        exit(0);
    }
    if (has_fault("exits-as-the-tool-did")) {
        exit(100);
    }
    if (has_fault("prints-a-line")) {
        printf("line 9: called.shelves shelve: printed by the library\n");
        fflush(stdout);
        _Exit(9);
    }
    while (has_fault("prints-without-end")) {
        printf("still here\n");
        fflush(stdout);
    }
    while (has_fault("never-comes-back")) {
    }
    *answer = 11;
    return WEIVEL_STATUS_OK;
}

static const called_table TABLE = {(uint32_t)sizeof(called_table),
                                   NULL,
                                   shelve,
                                   open_shelf,
                                   living,
                                   read_shelf,
                                   echo,
                                   judge,
                                   release_shelved,
                                   release_shelf,
                                   release_tree,
                                   release_refusal,
                                   later};

const char *called_contracts(void) {
    return called_text();
}

const void *called_table_of(void) {
    return &TABLE;
}
