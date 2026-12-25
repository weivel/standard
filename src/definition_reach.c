#include "definition_reach.h"

#include <string.h>

#include "allocation.h"

#define NO_HOLDER SIZE_MAX

typedef weivel_standard_described_type described_type;

typedef struct reach_walk {
    definition_reach *reach;
    held_by *held;
    /** For each struct, the first of `held` that says who holds it. */
    size_t *holders;
    /** The structs marked whose holders were not yet. */
    size_t *waiting;
} reach_walk;

static int names_a_struct(uint32_t kind, uint32_t element) {
    return kind == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
           ((kind == WEIVEL_STANDARD_DESCRIBED_POINTER || kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) &&
            element == WEIVEL_STANDARD_DESCRIBED_STRUCT);
}

int definition_reach_is(uint32_t item_kind, definition_reach_kind kind) {
    return item_kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION ||
           item_kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION ||
           (kind == REACHES_A_DESCRIPTION_TOO && item_kind == WEIVEL_STANDARD_DESCRIBED_DESCRIPTION);
}

static size_t count_members(const weivel_standard_description *description) {
    size_t count = 0;
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        count += description->types[at].member_count;
    }
    return count;
}

/** Notes who holds whom, and marks each struct that itself holds what is looked for. */
static void note_members(const reach_walk *walk) {
    const definition_reach *reach = walk->reach;
    const described_type *types = reach->description->types;
    size_t noted = 0;
    size_t type;
    size_t at;
    for (type = 0; type < reach->description->type_count; type++) {
        for (at = 0; at < types[type].member_count; at++) {
            const weivel_standard_described_member *member = &types[type].members[at];
            const described_type *held = names_a_struct(member->kind, member->element) && member->type != NULL
                                             ? named_index_find(&reach->types, member->type)
                                             : NULL;
            if (definition_reach_is(member->kind, REACHES_A_DEFINITION)) {
                reach->reached[type] |= REACHES_A_DEFINITION | REACHES_A_DESCRIPTION_TOO;
            } else if (definition_reach_is(member->kind, REACHES_A_DESCRIPTION_TOO)) {
                reach->reached[type] |= REACHES_A_DESCRIPTION_TOO;
            }
            if (held != NULL) {
                walk->held[noted].holder = type;
                walk->held[noted].next = walk->holders[held - types];
                walk->holders[held - types] = noted++;
            }
        }
    }
}

/** Hands one kind on from each struct marked with it to those that hold it. */
static void spread(const reach_walk *walk, definition_reach_kind kind) {
    unsigned char *reached = walk->reach->reached;
    size_t count = 0;
    size_t at;
    for (at = 0; at < walk->reach->description->type_count; at++) {
        if (reached[at] & kind) {
            walk->waiting[count++] = at;
        }
    }
    while (count > 0) {
        size_t held = walk->holders[walk->waiting[--count]];
        for (; held != NO_HOLDER; held = walk->held[held].next) {
            size_t holder = walk->held[held].holder;
            if (!(reached[holder] & kind)) {
                reached[holder] = (unsigned char)(reached[holder] | kind);
                walk->waiting[count++] = holder;
            }
        }
    }
}

/** Takes from the heap what a large description needs; 0 when memory ran out, with nothing taken but by `reach`. */
static int take_from_heap(reach_walk *walk, const weivel_standard_description *description, size_t members) {
    definition_reach *reach = walk->reach;
    size_t types = description->type_count;
    reach->is_allocated = 1;
    reach->reached = weivel_standard_memory_allocate_zeroed(types + 1, 1);
    walk->held = weivel_standard_memory_allocate_zeroed(members + 1, sizeof *walk->held);
    walk->holders = weivel_standard_memory_allocate_zeroed(2 * types + 1, sizeof *walk->holders);
    return reach->reached != NULL && walk->held != NULL && walk->holders != NULL &&
           named_index_make(&reach->types, description->types, sizeof *description->types, types);
}

static void take_from_room(reach_walk *walk, definition_reach_room *room,
                           const weivel_standard_description *description) {
    memset(room->reached, 0, sizeof room->reached);
    walk->reach->reached = room->reached;
    walk->held = room->held;
    walk->holders = room->holders;
    named_index_fill(&walk->reach->types, room->sorted, description->types, sizeof *description->types,
                     description->type_count);
}

static void walk_from_what_holds_one(reach_walk *walk, size_t types) {
    size_t at;
    walk->waiting = walk->holders + types;
    for (at = 0; at < types; at++) {
        walk->holders[at] = NO_HOLDER;
    }
    note_members(walk);
    spread(walk, REACHES_A_DEFINITION);
    spread(walk, REACHES_A_DESCRIPTION_TOO);
}

int definition_reach_make(definition_reach *reach, definition_reach_room *room,
                          const weivel_standard_description *description) {
    size_t members = count_members(description);
    reach_walk walk = {reach, NULL, NULL, NULL};
    int is_made = 1;
    reach->description = description;
    if (description->type_count <= REACH_ROOM_TYPES && members <= REACH_ROOM_MEMBERS) {
        take_from_room(&walk, room, description);
    } else {
        is_made = take_from_heap(&walk, description, members);
    }
    if (is_made) {
        walk_from_what_holds_one(&walk, description->type_count);
    }
    if (reach->is_allocated) {
        weivel_standard_memory_release(walk.held);
        weivel_standard_memory_release(walk.holders);
    }
    return is_made;
}

int definition_reach_of(const definition_reach *reach, const weivel_standard_described_parameter *parameter,
                        definition_reach_kind kind) {
    const described_type *type;
    if (definition_reach_is(parameter->kind, kind)) {
        return 1;
    }
    if (!names_a_struct(parameter->kind, parameter->element) || parameter->type == NULL) {
        return 0;
    }
    type = named_index_find(&reach->types, parameter->type);
    return type != NULL && (reach->reached[type - reach->description->types] & kind) != 0;
}

void definition_reach_release(definition_reach *reach) {
    if (reach->is_allocated) {
        weivel_standard_memory_release(reach->reached);
    }
    named_index_release(&reach->types);
    memset(reach, 0, sizeof *reach);
}
