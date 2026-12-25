#ifndef WEIVEL_STANDARD_DEFINITION_REACH_H
#define WEIVEL_STANDARD_DEFINITION_REACH_H

/**
 * @file
 * Which structs of a description hold a definition, themselves or through structs they hold or point at. Every struct is
 * answered by one walk, since an operation may name any of them and a description may have thousands of operations.
 */

#include "named_index.h"

#include "weivel/description.h"

typedef enum definition_reach_kind {
    /** A DEFINITION or a DESCRIBED_DEFINITION. */
    REACHES_A_DEFINITION = 1,
    /** One of those, or a DESCRIPTION. */
    REACHES_A_DESCRIPTION_TOO = 2
} definition_reach_kind;

/** That the struct `holder` holds or points at the one whose list this stands in; `next` is the list's next. */
typedef struct held_by {
    size_t holder;
    size_t next;
} held_by;

#define REACH_ROOM_TYPES 64u
#define REACH_ROOM_MEMBERS 256u

/** Room for the walk of a description of ordinary size, on the caller's stack, so checking one allocates nothing. */
typedef struct definition_reach_room {
    const char *const *sorted[REACH_ROOM_TYPES];
    held_by held[REACH_ROOM_MEMBERS];
    size_t holders[2 * REACH_ROOM_TYPES];
    unsigned char reached[REACH_ROOM_TYPES];
} definition_reach_room;

typedef struct definition_reach {
    const weivel_standard_description *description;
    named_index types;
    /** One for each struct: the definition_reach_kind bits it reaches. */
    unsigned char *reached;
    int is_allocated;
} definition_reach;

/** Whether an item of that kind is itself what `kind` asks for. */
int definition_reach_is(uint32_t item_kind, definition_reach_kind kind);

/**
 * Fills the empty `reach`, in `room`, which outlives it, when the description fits there; 0 when memory ran out. Every
 * struct of the description has a name of its own.
 */
int definition_reach_make(definition_reach *reach, definition_reach_room *room,
                          const weivel_standard_description *description);

/** Whether the parameter is what `kind` asks for, or a struct that reaches one. */
int definition_reach_of(const definition_reach *reach, const weivel_standard_described_parameter *parameter,
                        definition_reach_kind kind);

void definition_reach_release(definition_reach *reach);

#endif
