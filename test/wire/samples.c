#include "samples.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const weivel_standard_value FLAGS[] = {
    {WEIVEL_STANDARD_VALUE_BOOLEAN, 1, 0, NULL, 0, NULL, NULL, 0},
    {WEIVEL_STANDARD_VALUE_BOOLEAN, 0, 0, NULL, 0, NULL, NULL, 0},
    {WEIVEL_STANDARD_VALUE_NULL, 0, 0, NULL, 0, NULL, NULL, 0}};

static const weivel_standard_value EMPTY_LIST[] = {{WEIVEL_STANDARD_VALUE_LIST, 0, 0, NULL, 0, NULL, NULL, 0}};

static const weivel_standard_entry DEEP[] = {
    {"deep", 4, {WEIVEL_STANDARD_VALUE_LIST, 0, 0, NULL, 0, EMPTY_LIST, NULL, 1}}};

static const weivel_standard_entry ENTRIES[] = {
    {"name", 4, {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "\xC3\xBCn\xC3\xAF code", 9, NULL, NULL, 0}},
    {"count", 5, {WEIVEL_STANDARD_VALUE_NUMBER, 0, -3.5, NULL, 0, NULL, NULL, 0}},
    {"flags", 5, {WEIVEL_STANDARD_VALUE_LIST, 0, 0, NULL, 0, FLAGS, NULL, 3}},
    {"nested", 6, {WEIVEL_STANDARD_VALUE_RECORD, 0, 0, NULL, 0, NULL, DEEP, 1}},
    {"", 0, {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "", 0, NULL, NULL, 0}}};

static const weivel_standard_value TREE = {WEIVEL_STANDARD_VALUE_RECORD, 0, 0, NULL, 0, NULL, ENTRIES, 5};

static const weivel_standard_value VALUES[] = {
    {WEIVEL_STANDARD_VALUE_NUMBER, 0, 1e300, NULL, 0, NULL, NULL, 0},
    {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "two", 3, NULL, NULL, 0}};

static const char *const TAGS[] = {"alpha", NULL, "", "\xE2\x82\xAC"};
static const uint8_t BYTES[] = {0, 1, 2, 0xFF, 0x80, 0};
static const probe_point POINTS[] = {{"first", -1, 0.5}, {NULL, INT64_MIN, -0.0}};
static const probe_point BEST = {"best", INT64_MAX, 1e-300};
static const uint32_t NUMBERS[] = {0, 1, UINT32_MAX};
static const double RATIOS[] = {3.25, -1e10};
static const weivel_standard_value EXTRA = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "extra", 5, NULL, NULL, 0};

/** @implNote wider than 32 bits where `size_t` is, so a codec that narrows it shows; a 32-bit build takes the widest it holds. */
#if SIZE_MAX > UINT32_MAX
#define SAMPLE_AMOUNT ((size_t)0x123456789ull)
#else
#define SAMPLE_AMOUNT ((size_t)0x12345678u)
#endif

const weivel_standard_value *sample_tree(void) {
    return &TREE;
}

probe_sample full_sample(void) {
    probe_sample sample;
    memset(&sample, 0, sizeof sample);
    sample.size = (uint32_t)sizeof sample;
    sample.shade = PROBE_SHADE_DARK;
    sample.big = UINT64_MAX;
    sample.delta = INT64_MIN;
    sample.ratio = 0.1;
    sample.amount = SAMPLE_AMOUNT;
    sample.label = "label";
    sample.tags = TAGS;
    sample.tag_count = 4;
    sample.bytes = BYTES;
    sample.length = sizeof BYTES;
    sample.origin.label = "origin";
    sample.origin.x = 42;
    sample.origin.y = -2.5;
    sample.best = &BEST;
    sample.points = POINTS;
    sample.point_count = 2;
    sample.numbers = NUMBERS;
    sample.number_count = 3;
    sample.ratios = RATIOS;
    sample.ratio_count = 2;
    sample.held = TREE;
    sample.extra = &EXTRA;
    sample.values = VALUES;
    sample.value_count = 2;
    return sample;
}

probe_sample empty_sample(void) {
    probe_sample sample;
    memset(&sample, 0, sizeof sample);
    sample.size = (uint32_t)sizeof sample;
    return sample;
}

static int texts_equal(const char *expected, const char *actual) {
    if (expected == NULL || actual == NULL) {
        return expected == actual;
    }
    return strcmp(expected, actual) == 0;
}

static int doubles_identical(double expected, double actual) {
    return memcmp(&expected, &actual, sizeof expected) == 0;
}

int values_equal(const weivel_standard_value *expected, const weivel_standard_value *actual) {
    size_t at;
    if (expected->kind != actual->kind || expected->boolean != actual->boolean ||
        !doubles_identical(expected->number, actual->number) || expected->count != actual->count ||
        expected->length != actual->length) {
        return 0;
    }
    if (expected->kind == WEIVEL_STANDARD_VALUE_TEXT &&
        (actual->text == NULL || memcmp(expected->text, actual->text, expected->length) != 0 ||
         actual->text[actual->length] != '\0')) {
        return 0;
    }
    for (at = 0; expected->kind == WEIVEL_STANDARD_VALUE_LIST && at < expected->count; at++) {
        if (!values_equal(&expected->items[at], &actual->items[at])) {
            return 0;
        }
    }
    for (at = 0; expected->kind == WEIVEL_STANDARD_VALUE_RECORD && at < expected->count; at++) {
        const weivel_standard_entry *left = &expected->entries[at];
        const weivel_standard_entry *right = &actual->entries[at];
        if (left->key_length != right->key_length || memcmp(left->key, right->key, left->key_length) != 0 ||
            right->key[right->key_length] != '\0' || !values_equal(&left->value, &right->value)) {
            return 0;
        }
    }
    return 1;
}

static int points_equal(const probe_point *expected, const probe_point *actual) {
    return texts_equal(expected->label, actual->label) && expected->x == actual->x &&
           doubles_identical(expected->y, actual->y);
}

static int counted_texts_equal(const char *const *expected, const char *const *actual, size_t count) {
    size_t at;
    if (count == 0) {
        return actual == NULL;
    }
    for (at = 0; at < count; at++) {
        if (!texts_equal(expected[at], actual[at])) {
            return 0;
        }
    }
    return 1;
}

static int counted_points_equal(const probe_point *expected, const probe_point *actual, size_t count) {
    size_t at;
    if (count == 0) {
        return actual == NULL;
    }
    for (at = 0; at < count; at++) {
        if (!points_equal(&expected[at], &actual[at])) {
            return 0;
        }
    }
    return 1;
}

static int counted_values_equal(const weivel_standard_value *expected, const weivel_standard_value *actual,
                                size_t count) {
    size_t at;
    if (count == 0) {
        return actual == NULL;
    }
    for (at = 0; at < count; at++) {
        if (!values_equal(&expected[at], &actual[at])) {
            return 0;
        }
    }
    return 1;
}

static int scalars_equal(const probe_sample *expected, const probe_sample *actual) {
    return expected->size == actual->size && expected->shade == actual->shade && expected->big == actual->big &&
           expected->delta == actual->delta && doubles_identical(expected->ratio, actual->ratio) &&
           expected->amount == actual->amount;
}

static int arrays_equal(const probe_sample *expected, const probe_sample *actual) {
    return expected->tag_count == actual->tag_count &&
           counted_texts_equal(expected->tags, actual->tags, expected->tag_count) &&
           expected->length == actual->length &&
           (expected->length == 0 ? actual->bytes == NULL
                                  : memcmp(expected->bytes, actual->bytes, expected->length) == 0) &&
           expected->point_count == actual->point_count &&
           counted_points_equal(expected->points, actual->points, expected->point_count) &&
           expected->number_count == actual->number_count &&
           (expected->number_count == 0
                ? actual->numbers == NULL
                : memcmp(expected->numbers, actual->numbers, expected->number_count * sizeof(uint32_t)) == 0) &&
           expected->ratio_count == actual->ratio_count &&
           (expected->ratio_count == 0
                ? actual->ratios == NULL
                : memcmp(expected->ratios, actual->ratios, expected->ratio_count * sizeof(double)) == 0) &&
           expected->value_count == actual->value_count &&
           counted_values_equal(expected->values, actual->values, expected->value_count);
}

static int pointers_equal(const probe_sample *expected, const probe_sample *actual) {
    if ((expected->best == NULL) != (actual->best == NULL) || (expected->extra == NULL) != (actual->extra == NULL)) {
        return 0;
    }
    return (expected->best == NULL || points_equal(expected->best, actual->best)) &&
           (expected->extra == NULL || values_equal(expected->extra, actual->extra));
}

int samples_equal(const probe_sample *expected, const probe_sample *actual) {
    return scalars_equal(expected, actual) && texts_equal(expected->label, actual->label) &&
           arrays_equal(expected, actual) && points_equal(&expected->origin, &actual->origin) &&
           pointers_equal(expected, actual) && values_equal(&expected->held, &actual->held);
}

probe_node *outline_chain(size_t length) {
    probe_node *nodes = calloc(length * 2, sizeof *nodes);
    size_t at;
    if (nodes == NULL) {
        fprintf(stderr, "outline_chain: out of memory\n");
        exit(2);
    }
    for (at = 0; at < length; at++) {
        probe_node *node = &nodes[at * 2];
        probe_node *inside = &nodes[at * 2 + 1];
        node->label = at % 2 == 0 ? "even" : NULL;
        node->depth = (uint32_t)at;
        node->next = at + 1 < length ? &nodes[(at + 1) * 2] : NULL;
        node->content = inside;
        node->content_count = 1;
        inside->label = "inside";
        inside->depth = (uint32_t)at + 1;
    }
    return nodes;
}

void outline_free(probe_node *root) {
    free(root);
}

int outlines_equal(const probe_node *expected, const probe_node *actual) {
    while (expected != NULL && actual != NULL) {
        size_t at;
        if (!texts_equal(expected->label, actual->label) || expected->depth != actual->depth ||
            expected->content_count != actual->content_count) {
            return 0;
        }
        for (at = 0; at < expected->content_count; at++) {
            if (!outlines_equal(&expected->content[at], &actual->content[at])) {
                return 0;
            }
        }
        expected = expected->next;
        actual = actual->next;
    }
    return expected == NULL && actual == NULL;
}

static weivel_status identify_address(void *context, const char *type, void *handle, uint64_t *id) {
    const int *refuse = context;
    if (*refuse || type == NULL || strcmp(type, "probe_cursor") != 0) {
        return WEIVEL_STATUS_REFUSED;
    }
    *id = (uint64_t)(uintptr_t)handle;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_address(void *context, const char *type, uint64_t id, void **handle) {
    const int *refuse = context;
    if (*refuse || type == NULL || strcmp(type, "probe_cursor") != 0) {
        return WEIVEL_STATUS_REFUSED;
    }
    *handle = (void *)(uintptr_t)id;
    return WEIVEL_STATUS_OK;
}

weivel_standard_wire_handles address_handles(int *refuse) {
    weivel_standard_wire_handles handles;
    memset(&handles, 0, sizeof handles);
    handles.size = (uint32_t)sizeof handles;
    handles.context = refuse;
    handles.identify = identify_address;
    handles.find = find_address;
    return handles;
}

weivel_standard_wire_contract *contract_of(const weivel_standard_description *description) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    if (weivel_standard_wire_contract_make(description, &contract, &refusal) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "contract_of: refused at %s: %s\n", refusal.path == NULL ? "" : refusal.path,
                refusal.detail == NULL ? "" : refusal.detail);
        exit(2);
    }
    return contract;
}
