#ifndef WEIVEL_CALLS_GIVEN_H
#define WEIVEL_CALLS_GIVEN_H

/**
 * @file
 * Turns the JSON of a line into the memory a call takes, by the description alone. What a line expects is turned the
 * same way, so both are held to one set of rules and only memory is compared later.
 *
 * - A number is a JSON number, and beyond 2^53 a decimal text; an f64 may be "nan", "inf" or "-inf". An enum's value is
 *   its entry's name or its number.
 * - A text is a text, texts and arrays are arrays, bytes an array of numbers from 0 to 255. A count is never written.
 * - A struct is an object. A member not named is empty, and nobody writes `size`, a context or a storage.
 * - A value is plain JSON, null being the value null; {"$none": true} is no value at all.
 * - A handle or an answered table is "$name", read so only where one of them stands. A table handed in is the list of
 *   calls it must hear.
 * - null is NULL. For an answer or a refusal among the inputs it hands in NULL in its place.
 */

#include "field.h"
#include "weivel/json.h"
#include "written.h"

/** A handle or a table one line's answers give and later lines use. */
typedef struct kept_name {
    struct kept_name *next;
    /** With its `$`. */
    const char *name;
    size_t line;
    /** The handle's type, or NULL for a table. */
    const char *handle;
    /** The table's description, or NULL for a handle. */
    const weivel_standard_description *definition;
    /** Where the answer holding it lies, and what stood there once the call answered. */
    void *const *place;
    void *value;
    /** Whether a line before the one being read released it. */
    int is_dead;
    /** Whether the line that gives it is skipped. */
    int is_skipped;
} kept_name;

/** Where a kept name's value goes before the call. */
typedef struct name_use {
    struct name_use *next;
    void **place;
    kept_name *name;
} name_use;

struct heard_table;

/** The line being turned. A refusal is told in `why`, with the line's number and the path of the value. */
typedef struct giving {
    arena *from;
    written_text *why;
    kept_name **names;
    size_t line;
    caller_age age;
    /** Whether what the line expects is being turned, where a name is kept and not used. */
    int is_expected;
    /** Whether the line gives what a caller of this age does not have. */
    int is_skipped;
    name_use *uses;
    struct heard_table *tables;
    /** The form of the file, which says the statuses its lines may name. */
    unsigned form;
} giving;

/** Fills the fields the object names; 0 with `why` for a name or a value the description has no place for. */
int give_fields(giving *state, const field_list *fields, const weivel_json_value *object, const char *path);

/** Whether every input is named; 0 with `why` naming the first that is not. */
int give_checks_inputs(giving *state, const field_list *parameters, const weivel_json_value *inputs);

/** Refuses the line, `path` naming the value in it that is wrong. */
int give_refuse(giving *state, const char *path, const char *what, const char *fix);

/** The kept name `name`, or NULL. */
kept_name *name_kept(kept_name *names, const char *name);

/** The name as a line may use it: given before and not released; NULL with `why`. */
kept_name *give_use(giving *state, const char *path, const char *name);

int json_is_none(const weivel_json_value *value);

#endif
