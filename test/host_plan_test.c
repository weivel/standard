/**
 * @file
 * What was appended to a plan and to a tick's answer after their last member, the plan's exports and imports and the
 * tick's joins: a program reads an answer of a provider compiled before them as naming none, and one of a provider
 * compiled with them as they were answered.
 */

#include "check.h"
#include "sized.h"

#include "weivel/host.h"

#include <stddef.h>
#include <string.h>

static const char *const CAPABILITIES[] = {"notes.saved"};
static const uint8_t SECRET[] = {1, 2, 3, 4};

static weivel_standard_host_plan answered_plan(uint32_t size) {
    static const weivel_standard_host_export exports[] = {{CAPABILITIES, 1, "/run/a", SECRET, sizeof SECRET}};
    static const weivel_standard_host_import imports[] = {{"/run/b", SECRET, sizeof SECRET}};
    weivel_standard_host_plan plan;
    memset(&plan, 0, sizeof plan);
    plan.size = size;
    plan.mode = WEIVEL_STANDARD_HOST_SERVE;
    plan.event_queue_capacity = 8;
    plan.exports = exports;
    plan.export_count = 1;
    plan.imports = imports;
    plan.import_count = 1;
    return plan;
}

static void a_plan_from_before_the_members_names_no_export_or_import(void) {
    weivel_standard_host_plan answered =
        answered_plan((uint32_t)(offsetof(weivel_standard_host_plan, event_queue_capacity) + sizeof(uint32_t)));
    weivel_standard_host_plan read;
    weivel_standard_sized_read(&read, sizeof read, &answered);
    CHECK(read.event_queue_capacity == 8);
    CHECK(read.exports == NULL && read.export_count == 0 && read.imports == NULL && read.import_count == 0);
}

static void a_plan_with_the_members_names_them(void) {
    weivel_standard_host_plan answered = answered_plan((uint32_t)sizeof(weivel_standard_host_plan));
    weivel_standard_host_plan read;
    weivel_standard_sized_read(&read, sizeof read, &answered);
    CHECK(read.export_count == 1 && read.exports != NULL && read.exports[0].capability_count == 1);
    CHECK(read.exports != NULL && strcmp(read.exports[0].capabilities[0], "notes.saved") == 0);
    CHECK(read.exports != NULL && read.exports[0].secret_length == 4);
    CHECK(read.exports != NULL && strcmp(read.exports[0].endpoint, "/run/a") == 0);
    CHECK(read.import_count == 1 && read.imports != NULL && strcmp(read.imports[0].endpoint, "/run/b") == 0);
}

static void the_members_follow_every_earlier_one(void) {
    size_t last_before = offsetof(weivel_standard_host_plan, event_queue_capacity);
    size_t exports = offsetof(weivel_standard_host_plan, exports);
    size_t end_of_imports = offsetof(weivel_standard_host_plan, import_count) + sizeof(size_t);
    CHECK(exports > last_before);
    CHECK(end_of_imports == sizeof(weivel_standard_host_plan));
}

static weivel_standard_host_next answered_next(uint32_t size) {
    static const weivel_standard_host_join joins[] = {{7, "/run/c", SECRET, sizeof SECRET}};
    weivel_standard_host_next next;
    memset(&next, 0, sizeof next);
    next.size = size;
    next.has_next = 1;
    next.next = 40;
    next.joins = joins;
    next.join_count = 1;
    return next;
}

static void a_tick_from_before_the_joins_names_none(void) {
    weivel_standard_host_next answered =
        answered_next((uint32_t)(offsetof(weivel_standard_host_next, storage) + sizeof(void *)));
    weivel_standard_host_next read;
    weivel_standard_sized_read(&read, sizeof read, &answered);
    CHECK(read.has_next == 1 && read.next == 40);
    CHECK(read.joins == NULL && read.join_count == 0);
}

static void a_tick_with_the_joins_names_them(void) {
    weivel_standard_host_next answered = answered_next((uint32_t)sizeof(weivel_standard_host_next));
    weivel_standard_host_next read;
    weivel_standard_sized_read(&read, sizeof read, &answered);
    CHECK(read.join_count == 1 && read.joins != NULL && read.joins[0].id == 7);
    CHECK(read.joins != NULL && strcmp(read.joins[0].endpoint, "/run/c") == 0 && read.joins[0].secret_length == 4);
}

int main(void) {
    a_tick_from_before_the_joins_names_none();
    a_tick_with_the_joins_names_them();
    a_plan_from_before_the_members_names_no_export_or_import();
    a_plan_with_the_members_names_them();
    the_members_follow_every_earlier_one();
    return check_summary("host_plan_test");
}
