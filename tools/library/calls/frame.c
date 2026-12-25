#include "frame.h"

#include "weivel/value.h"

/** Room for any one value a parameter passes. */
typedef union frame_slot {
    uint64_t whole;
    double real;
    void *pointer;
} frame_slot;

#define TREE_MEMBER(member, kind)                                                                                     \
    {#member, offsetof(weivel_standard_value_tree, member), sizeof(((weivel_standard_value_tree *)0)->member), kind,  \
     WEIVEL_STANDARD_DESCRIBED_NONE, NULL, NULL, NULL}

static const weivel_standard_described_member TREE_MEMBERS[] = {
    TREE_MEMBER(size, WEIVEL_STANDARD_DESCRIBED_U32),
    TREE_MEMBER(root, WEIVEL_STANDARD_DESCRIBED_VALUE),
    TREE_MEMBER(storage, WEIVEL_STANDARD_DESCRIBED_STORAGE),
};

/** An answered value's tree, described as any other struct a caller owns. */
static const weivel_standard_described_type TREE = {
    "weivel_standard_value_tree", sizeof(weivel_standard_value_tree),
    offsetof(weivel_standard_value_tree, storage) + sizeof(void *), TREE_MEMBERS, 3};

const weivel_standard_described_type *call_frame_struct(const call_frame *frame, size_t at) {
    const field *asked = &frame->fields.fields[at];
    if (asked->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        return &TREE;
    }
    return asked->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && asked->element == WEIVEL_STANDARD_DESCRIBED_STRUCT
               ? type_named(frame->description, asked->type)
               : NULL;
}

static int make_answer(arena *from, call_frame *frame, size_t at) {
    const weivel_standard_described_type *type = call_frame_struct(frame, at);
    field *made = &frame->fields.fields[at];
    frame->handed[at] = type != NULL ? struct_empty(from, type, frame->age) : arena_take(from, 1, sizeof(frame_slot));
    frame->arguments[at] = &frame->handed[at];
    made->handed = &frame->handed[at];
    made->place = frame->handed[at];
    if (type == &TREE && frame->handed[at] != NULL) {
        made->place = &((weivel_standard_value_tree *)frame->handed[at])->root;
    } else if (type != NULL) {
        made->place = &frame->handed[at];
    }
    return frame->handed[at] != NULL;
}

int call_frame_make(arena *from, const weivel_standard_description *description, size_t operation, caller_age age,
                    call_frame *frame) {
    size_t count = description->operations[operation].parameter_count - 1;
    size_t at;
    frame->description = description;
    frame->operation = &description->operations[operation];
    frame->age = age;
    frame->handed = arena_take(from, count, sizeof *frame->handed);
    frame->arguments = arena_take(from, count, sizeof *frame->arguments);
    for (at = 0; frame->arguments != NULL && at < count; at++) {
        frame->arguments[at] = arena_take(from, 1, sizeof(frame_slot));
    }
    if (from->failed || !fields_of_parameters(from, description, frame->operation, frame->arguments, &frame->fields)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (frame->fields.fields[at].role != WEIVEL_STANDARD_DESCRIBED_INPUT && !make_answer(from, frame, at)) {
            return 0;
        }
    }
    return 1;
}

int call_frame_is_untouched(const call_frame *frame, size_t at) {
    const weivel_standard_described_type *type = call_frame_struct(frame, at);
    const frame_slot *slot = frame->handed[at];
    if (slot == NULL) {
        return 1;
    }
    return type == NULL ? slot->whole == 0
                        : struct_is_empty(type, slot, frame->age) && struct_is_kept_within(type, slot, frame->age);
}
