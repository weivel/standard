/* Written by weivel-describe from the headers it includes; edit them, not this file. */

#include <stddef.h>
#include <stdint.h>

#include "weivel/description.h"
#include "cancels.h"

static const weivel_standard_described_member cancels_probe_note_members[] = {
    {.name = "size",
     .offset = offsetof(probe_note, size),
     .size = sizeof(((probe_note *)0)->size),
     .kind = WEIVEL_STANDARD_DESCRIBED_U32,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "token",
     .offset = offsetof(probe_note, token),
     .size = sizeof(((probe_note *)0)->token),
     .kind = WEIVEL_STANDARD_DESCRIBED_U64,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "label",
     .offset = offsetof(probe_note, label),
     .size = sizeof(((probe_note *)0)->label),
     .kind = WEIVEL_STANDARD_DESCRIBED_TEXT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "volume",
     .offset = offsetof(probe_note, volume),
     .size = sizeof(((probe_note *)0)->volume),
     .kind = WEIVEL_STANDARD_DESCRIBED_U32,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = "probe_volume",
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_member cancels_probe_request_members[] = {
    {.name = "size",
     .offset = offsetof(probe_request, size),
     .size = sizeof(((probe_request *)0)->size),
     .kind = WEIVEL_STANDARD_DESCRIBED_U32,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "token",
     .offset = offsetof(probe_request, token),
     .size = sizeof(((probe_request *)0)->token),
     .kind = WEIVEL_STANDARD_DESCRIBED_U64,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "note",
     .offset = offsetof(probe_request, note),
     .size = sizeof(((probe_request *)0)->note),
     .kind = WEIVEL_STANDARD_DESCRIBED_POINTER,
     .element = WEIVEL_STANDARD_DESCRIBED_STRUCT,
     .type = "probe_note",
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_member cancels_probe_waiter_members[] = {
    {.name = "size",
     .offset = offsetof(probe_waiter, size),
     .size = sizeof(((probe_waiter *)0)->size),
     .kind = WEIVEL_STANDARD_DESCRIBED_U32,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "context",
     .offset = offsetof(probe_waiter, context),
     .size = sizeof(((probe_waiter *)0)->context),
     .kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_enum_entry cancels_probe_volume_entries[] = {
    {.name = "PROBE_QUIET", .number = PROBE_QUIET},
    {.name = "PROBE_LOUD", .number = PROBE_LOUD}};

static const weivel_standard_described_parameter cancels_wait_parameters[] = {
    {.name = "context",
     .kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "ticket",
     .kind = WEIVEL_STANDARD_DESCRIBED_U64,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_parameter cancels_cancel_parameters[] = {
    {.name = "context",
     .kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "ticket",
     .kind = WEIVEL_STANDARD_DESCRIBED_U64,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_parameter cancels_handle_parameters[] = {
    {.name = "context",
     .kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "argument",
     .kind = WEIVEL_STANDARD_DESCRIBED_POINTER,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_STRUCT,
     .type = "probe_request",
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_parameter cancels_cancel_handling_parameters[] = {
    {.name = "context",
     .kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL},
    {.name = "argument",
     .kind = WEIVEL_STANDARD_DESCRIBED_POINTER,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_STRUCT,
     .type = "probe_request",
     .count = NULL,
     .release = NULL},
    {.name = "receipt",
     .kind = WEIVEL_STANDARD_DESCRIBED_U64,
     .role = WEIVEL_STANDARD_DESCRIBED_INPUT,
     .element = WEIVEL_STANDARD_DESCRIBED_NONE,
     .type = NULL,
     .count = NULL,
     .release = NULL}};

static const weivel_standard_described_type cancels_types[] = {
    {.name = "probe_note",
     .size = sizeof(probe_note),
     .first_shape = offsetof(probe_note, volume) + sizeof(((probe_note *)0)->volume),
     .members = cancels_probe_note_members,
     .member_count = sizeof(cancels_probe_note_members) / sizeof(cancels_probe_note_members[0])},
    {.name = "probe_request",
     .size = sizeof(probe_request),
     .first_shape = offsetof(probe_request, note) + sizeof(((probe_request *)0)->note),
     .members = cancels_probe_request_members,
     .member_count = sizeof(cancels_probe_request_members) / sizeof(cancels_probe_request_members[0])},
    {.name = "probe_waiter",
     .size = sizeof(probe_waiter),
     .first_shape = offsetof(probe_waiter, cancel_handling) + sizeof(((probe_waiter *)0)->cancel_handling),
     .members = cancels_probe_waiter_members,
     .member_count = sizeof(cancels_probe_waiter_members) / sizeof(cancels_probe_waiter_members[0])}};

static const weivel_standard_described_enum cancels_enums[] = {
    {.name = "probe_volume",
     .entries = cancels_probe_volume_entries,
     .entry_count = sizeof(cancels_probe_volume_entries) / sizeof(cancels_probe_volume_entries[0])}};

static const weivel_standard_described_operation cancels_operations[] = {
    {.name = "wait",
     .offset = offsetof(probe_waiter, wait),
     .returns = WEIVEL_STANDARD_DESCRIBED_STATUS,
     .parameters = cancels_wait_parameters,
     .parameter_count = sizeof(cancels_wait_parameters) / sizeof(cancels_wait_parameters[0])},
    {.name = "cancel",
     .offset = offsetof(probe_waiter, cancel),
     .returns = WEIVEL_STANDARD_DESCRIBED_STATUS,
     .parameters = cancels_cancel_parameters,
     .parameter_count = sizeof(cancels_cancel_parameters) / sizeof(cancels_cancel_parameters[0])},
    {.name = "handle",
     .offset = offsetof(probe_waiter, handle),
     .returns = WEIVEL_STANDARD_DESCRIBED_STATUS,
     .parameters = cancels_handle_parameters,
     .parameter_count = sizeof(cancels_handle_parameters) / sizeof(cancels_handle_parameters[0])},
    {.name = "cancel_handling",
     .offset = offsetof(probe_waiter, cancel_handling),
     .returns = WEIVEL_STANDARD_DESCRIBED_STATUS,
     .parameters = cancels_cancel_handling_parameters,
     .parameter_count = sizeof(cancels_cancel_handling_parameters) / sizeof(cancels_cancel_handling_parameters[0])}};

static const char *const cancels_blocking[] = {"wait", "handle"};

static const weivel_standard_described_copy cancels_cancel_copies[] = {
    {.to = "ticket", .from = "ticket"}};

static const weivel_standard_described_copy cancels_cancel_handling_copies[] = {
    {.to = "argument.token", .from = "argument.token"},
    {.to = "argument.note.token", .from = "argument.note.token"},
    {.to = "argument.note.label", .from = "argument.note.label"},
    {.to = "argument.note.volume", .from = "argument.note.volume"},
    {.to = "receipt", .from = "argument.token"}};

static const weivel_standard_described_cancel cancels_cancels[] = {
    {.operation = "cancel",
     .cancelled = "wait",
     .copies = cancels_cancel_copies,
     .copy_count = sizeof(cancels_cancel_copies) / sizeof(cancels_cancel_copies[0])},
    {.operation = "cancel_handling",
     .cancelled = "handle",
     .copies = cancels_cancel_handling_copies,
     .copy_count = sizeof(cancels_cancel_handling_copies) / sizeof(cancels_cancel_handling_copies[0])}};

static const weivel_standard_description cancels_description = {
    .size = (uint32_t)sizeof(weivel_standard_description),
    .definition = "probe_waiter",
    .types = cancels_types,
    .type_count = sizeof(cancels_types) / sizeof(cancels_types[0]),
    .enums = cancels_enums,
    .enum_count = sizeof(cancels_enums) / sizeof(cancels_enums[0]),
    .operations = cancels_operations,
    .operation_count = sizeof(cancels_operations) / sizeof(cancels_operations[0]),
    .blocking = cancels_blocking,
    .blocking_count = sizeof(cancels_blocking) / sizeof(cancels_blocking[0]),
    .definitions = NULL,
    .definition_count = 0,
    .answered_by = NULL,
    .borrowing = NULL,
    .borrowing_count = 0,
    .cancels = cancels_cancels,
    .cancel_count = sizeof(cancels_cancels) / sizeof(cancels_cancels[0]),
    .revision = 4u};

const weivel_standard_description *cancels_description_of(void);

const weivel_standard_description *cancels_description_of(void) {
    return &cancels_description;
}
