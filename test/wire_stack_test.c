/**
 * @file
 * The deepest part the default limits let a peer send, encoded and decoded on a thread with a 256 KiB stack, the
 * smallest a host program is expected to run a connection on: a struct pointing at its own kind, and a value tree,
 * each at the depth limit, and one step past it refused. Run as `wire_stack_test <stack KiB> <depth>` it instead
 * crosses both at that depth on that stack, which is how the default limit was measured.
 */

#include "test_threads.h"

#include "check.h"
#include "wire/probe.h"
#include "wire/samples.h"

#include "weivel/value.h"
#include "weivel/wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROBE_PARAMETERS 12
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANITIZED 1
#endif
#endif

/**
 * @implNote A sanitizer's redzones make every frame several times larger, so a sanitized build is given four times
 * the stack: it still proves the walk reads nothing it should not, and the plain builds prove the size.
 */
#if defined(SANITIZED)
#define SMALLEST_STACK ((size_t)4 * 256 * 1024)
#else
#define SMALLEST_STACK ((size_t)256 * 1024)
#endif

typedef struct deep_crossing {
    weivel_standard_wire_contract *contract;
    uint32_t depth;
    weivel_standard_wire_limits limits;
    weivel_status outline_status;
    weivel_status tree_status;
} deep_crossing;

static weivel_standard_wire_buffer empty_buffer(void) {
    weivel_standard_wire_buffer buffer;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    return buffer;
}

static void release_storages(void **storages) {
    size_t at;
    for (at = 0; at < PROBE_PARAMETERS; at++) {
        weivel_standard_wire_storage_release(storages[at]);
        storages[at] = NULL;
    }
}

/** A chain whose deepest node lies `depth` steps below the parameter, its `content` empty. */
static weivel_status cross_outline(deep_crossing *crossing, uint32_t depth) {
    probe_node *chain = calloc(depth, sizeof *chain);
    const probe_node *node = chain;
    const probe_node *arrived = NULL;
    void *unused = NULL;
    void *sent[] = {&node, &unused, &unused};
    void *received[] = {&arrived, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_status status;
    uint32_t at;
    for (at = 0; at + 1 < depth; at++) {
        chain[at].next = &chain[at + 1];
    }
    status = weivel_standard_wire_encode(crossing->contract, PROBE_OUTLINE, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL,
                                         &crossing->limits, &buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(crossing->contract, PROBE_OUTLINE, WEIVEL_STANDARD_WIRE_INPUTS,
                                             buffer.bytes, buffer.length, received, NULL, &crossing->limits,
                                             storages, NULL);
    }
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
    free(chain);
    return status;
}

/** Lists nested inside lists, the deepest `depth` steps below the parameter. */
static weivel_status cross_tree(deep_crossing *crossing, uint32_t depth) {
    weivel_standard_value *lists = calloc(depth, sizeof *lists);
    const weivel_standard_value *value = lists;
    const weivel_standard_value *arrived = NULL;
    void *unused = NULL;
    void *sent[] = {&value, &unused, &unused};
    void *received[] = {&arrived, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_status status;
    uint32_t at;
    for (at = 0; at < depth; at++) {
        lists[at].kind = WEIVEL_STANDARD_VALUE_LIST;
        lists[at].items = at + 1 < depth ? &lists[at + 1] : NULL;
        lists[at].count = at + 1 < depth ? 1 : 0;
    }
    status = weivel_standard_wire_encode(crossing->contract, PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL,
                                         &crossing->limits, &buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(crossing->contract, PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS,
                                             buffer.bytes, buffer.length, received, NULL, &crossing->limits,
                                             storages, NULL);
    }
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
    free(lists);
    return status;
}

static void cross_both(void *argument) {
    deep_crossing *crossing = argument;
    crossing->outline_status = cross_outline(crossing, crossing->depth);
    crossing->tree_status = cross_tree(crossing, crossing->depth);
}

static void cross_on_a_small_stack(deep_crossing *crossing, size_t stack_bytes) {
    started_thread thread;
    CHECK(thread_start_with_stack(&thread, cross_both, crossing, stack_bytes));
    thread_join(&thread);
}

static void the_deepest_part_fits_the_smallest_stack(weivel_standard_wire_contract *contract) {
    deep_crossing crossing;
    memset(&crossing, 0, sizeof crossing);
    crossing.contract = contract;
    crossing.depth = WEIVEL_STANDARD_WIRE_DEPTH_LIMIT;
    cross_on_a_small_stack(&crossing, SMALLEST_STACK);
    CHECK(crossing.outline_status == WEIVEL_STATUS_OK);
    CHECK(crossing.tree_status == WEIVEL_STATUS_OK);
    crossing.depth = WEIVEL_STANDARD_WIRE_DEPTH_LIMIT + 1;
    cross_on_a_small_stack(&crossing, SMALLEST_STACK);
    CHECK(crossing.outline_status == WEIVEL_STATUS_MALFORMED);
    CHECK(crossing.tree_status == WEIVEL_STATUS_MALFORMED);
}

static int measure(weivel_standard_wire_contract *contract, size_t stack_kib, uint32_t depth) {
    deep_crossing crossing;
    memset(&crossing, 0, sizeof crossing);
    crossing.contract = contract;
    crossing.depth = depth;
    crossing.limits.size = (uint32_t)sizeof crossing.limits;
    crossing.limits.depth = depth;
    cross_on_a_small_stack(&crossing, stack_kib * 1024);
    printf("depth %u on %zu KiB: outline %d, tree %d\n", (unsigned)depth, stack_kib, (int)crossing.outline_status,
           (int)crossing.tree_status);
    return crossing.outline_status == WEIVEL_STATUS_OK && crossing.tree_status == WEIVEL_STATUS_OK ? 0 : 1;
}

int main(int argument_count, char **arguments) {
    weivel_standard_wire_contract *contract = contract_of(wire_probe_description());
    int code;
    if (argument_count == 3) {
        code = measure(contract, (size_t)atoi(arguments[1]), (uint32_t)atoi(arguments[2]));
        weivel_standard_wire_contract_release(contract);
        return code;
    }
    the_deepest_part_fits_the_smallest_stack(contract);
    weivel_standard_wire_contract_release(contract);
    return check_summary("wire_stack_test");
}
