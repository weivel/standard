#include "case_deadline.h"
#include "check.h"
#include "test_threads.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "lock.h"
#include "weivel/wire_engine.h"
#include "weivel/wire_staged.h"
#include "wire_bytes.h"
#include "wire_engine_internal.h"
#include "wire/engine_pair.h"
#include "wire/kinds.h"
#include "wire/probe.h"
#include "wire/releasing.h"
#include "wire/samples.h"

/**
 * @file
 * Every kind of answer a release can carry, answered across an engine pair and released, leaves no block of the
 * standard's allocator once both engines are gone: a C caller's through its stand-in, a binding's through the staged
 * form, and the serving side's of each kind of provider. Nor does a call any allocation of which failed, on either
 * side, and its caller is always answered.
 */

enum { RELEASING_COUNT = 0, RELEASING_LEND = 1, RELEASING_WEIGH = 2 };

#define HOST_TOKEN 77u
#define LISTENER_TOKEN 78u
#define SERVE_INPUTS 44u

/* The providers in C, which own nothing of what they answer. */

static weivel_status reflects(void *context, const probe_sample *sample, probe_reflection *reflection,
                              weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    reflection->sample = *sample;
    return WEIVEL_STATUS_OK;
}

static weivel_status answers_a_tree(void *context, const weivel_standard_value *value,
                                    weivel_standard_value_tree *tree, weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    tree->root = *value;
    return WEIVEL_STATUS_OK;
}

static weivel_status outlines(void *context, const probe_node *node, probe_outline *copy,
                              weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    copy->root = *node;
    return WEIVEL_STATUS_OK;
}

static weivel_status finds(void *context, const char *key, const char *const *keys, size_t key_count,
                           const uint8_t *bytes, size_t length, const char **found,
                           weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)bytes;
    (void)length;
    if (key_count == 0) {
        if (refusal != NULL) {
            refusal->detail = key;
            refusal->fix = "hold a key";
        }
        return WEIVEL_STATUS_REFUSED;
    }
    *found = keys[0];
    return WEIVEL_STATUS_OK;
}

static void releases_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static probe a_probe(void) {
    probe made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.reflect = reflects;
    made.tree = answers_a_tree;
    made.outline = outlines;
    made.find = finds;
    made.release_reflection = (void (*)(void *, probe_reflection *))releases_nothing;
    made.release_tree = (void (*)(void *, weivel_standard_value_tree *))releases_nothing;
    made.release_outline = (void (*)(void *, probe_outline *))releases_nothing;
    made.release_cursor = (void (*)(void *, probe_cursor *))releases_nothing;
    made.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))releases_nothing;
    return made;
}

static weivel_status hears(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

static weivel_status wakes(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

static const listener LENT = {(uint32_t)sizeof(listener), NULL, hears, wakes};

static weivel_status counts(void *context, uint64_t amount, tally *answer) {
    (void)context;
    answer->count = (uint32_t)amount;
    answer->label = "counted";
    return WEIVEL_STATUS_OK;
}

static weivel_status lends(void *context, uint64_t amount, lease *answer) {
    (void)context;
    (void)amount;
    answer->lent = &LENT;
    answer->label = "lent";
    return WEIVEL_STATUS_OK;
}

static weivel_status weighs(void *context, uint64_t amount, weivel_standard_value_tree *tree, const char **name) {
    (void)context;
    (void)amount;
    tree->root = *sample_tree();
    *name = "weighed";
    return WEIVEL_STATUS_OK;
}

static releasing a_releasing(void) {
    releasing made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.count = counts;
    made.lend = lends;
    made.weigh = weighs;
    made.release_tally = (void (*)(void *, tally *))releases_nothing;
    made.release_lease = (void (*)(void *, lease *))releases_nothing;
    made.release_tree = (void (*)(void *, weivel_standard_value_tree *))releases_nothing;
    return made;
}

/* The provider a binding serves. */

typedef struct staged_answer {
    uint8_t bytes[64];
    size_t length;
} staged_answer;

static void put_u32(staged_answer *staged, uint32_t value) {
    wire_put_u32(staged->bytes + staged->length, value);
    staged->length += 4;
}

static void put_text(staged_answer *staged, const char *text) {
    put_u32(staged, (uint32_t)strlen(text));
    memcpy(staged->bytes + staged->length, text, strlen(text));
    staged->length += strlen(text);
}

static void answer_staged(pair_side *side, uint64_t call, uint32_t status, const uint8_t *bytes, size_t length) {
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = bytes;
    area.in_capacity = length;
    CHECK(side->api->answer(side->engine, &area, call, status) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Answers what the call was handed: a staged POINTER less its presence byte is the staged answer copying it. */
static void answer_the_input(pair_side *side, const uint8_t *record) {
    CHECK(record[SERVE_INPUTS] == 1);
    answer_staged(side, wire_get_u64(record + 8), WEIVEL_STATUS_OK, record + SERVE_INPUTS + 1,
                  wire_get_u32(record + 4) - (SERVE_INPUTS + 1));
}

static void refuse_staged(pair_side *side, uint64_t call) {
    staged_answer staged = {{0}, 0};
    put_text(&staged, "nothing found");
    put_text(&staged, "hold a key");
    answer_staged(side, call, WEIVEL_STATUS_REFUSED, staged.bytes, staged.length);
}

static uint64_t adopt_a_listener(pair_side *side) {
    weivel_standard_wire_engine_adoption adoption;
    uint64_t reference = 0;
    uint64_t generation = 0;
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = LISTENER_TOKEN;
    adoption.description = releasing_description()->definitions[0];
    CHECK(side->api->adopt(side->engine, &adoption, &reference, &generation) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return reference;
}

static void stage_the_lease(pair_side *side, staged_answer *staged) {
    wire_put_u64(staged->bytes, adopt_a_listener(side));
    staged->length = 8;
    put_u32(staged, 2);
    staged->bytes[staged->length++] = 3;
    put_text(staged, "lent");
}

static void lend_staged(pair_side *side, uint64_t call) {
    staged_answer staged = {{0}, 0};
    stage_the_lease(side, &staged);
    answer_staged(side, call, WEIVEL_STATUS_OK, staged.bytes, staged.length);
}

static void serve_the_probe(pair_side *side, const uint8_t *record) {
    if (wire_get_u32(record) != WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        return;
    }
    if (wire_get_u32(record + 28) == PROBE_FIND) {
        refuse_staged(side, wire_get_u64(record + 8));
    } else {
        answer_the_input(side, record);
    }
}

static void serve_the_lease(pair_side *side, const uint8_t *record) {
    if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        CHECK(wire_get_u32(record + 28) == RELEASING_LEND);
        lend_staged(side, wire_get_u64(record + 8));
    }
}

/** Answers `tree` in the engine's memory, handed the call's native arguments. */
static void serve_a_tree_natively(pair_side *side, const uint8_t *record) {
    void **arguments;
    const weivel_standard_value *value;
    weivel_standard_value_tree *tree;
    if (wire_get_u32(record) != WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        return;
    }
    arguments = (void **)(uintptr_t)wire_get_u64(record + 36);
    memcpy(&value, arguments[0], sizeof value);
    memcpy(&tree, arguments[1], sizeof tree);
    tree->root = *value;
    CHECK(side->api->answer(side->engine, NULL, wire_get_u64(record + 8), WEIVEL_STATUS_OK) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/* A pair serving one provider, and what it leaves. */

/** What the importer's binding was last answered, written by its drain under the side's lock. */
typedef struct answered {
    uint32_t status;
    uint64_t first_reference;
} answered;

static void keep_answered(pair_side *side, const uint8_t *record) {
    answered *last = side->user;
    if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        weivel_standard_lock_acquire(side->lock);
        last->status = wire_get_u32(record + 16);
        last->first_reference = wire_get_u32(record + 4) >= 28 ? wire_get_u64(record + 20) : 0;
        weivel_standard_lock_release(side->lock);
    }
}

typedef struct served {
    const weivel_standard_description *description;
    const void *definition;
    uint32_t serving;
    void (*serve)(pair_side *side, const uint8_t *record);
    /** The importer's bound; 0 for C's default. */
    uint64_t kept_answer_bytes;
} served;

static void provide(pair_side *exporter, const char *const *capability, const served *provided) {
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider provider;
    uint64_t id = 0;
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capability;
    planned.capability_count = 1;
    CHECK(exporter->api->export_capabilities(exporter->engine, &planned, &exporter->export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.import_name = "fixture";
    provider.identity = "fixture.identity";
    provider.serving = provided->serving;
    provider.token = HOST_TOKEN;
    provider.capabilities = capability;
    provider.definitions = &provided->definition;
    provider.capability_count = 1;
    CHECK(exporter->api->provide(exporter->engine, exporter->export_id, &provider, &id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static int stand(pair *made, const served *provided, answered *last) {
    static const char *const capability = "fixture";
    weivel_standard_wire_engine_bounds bounds;
    memset(&bounds, 0, sizeof bounds);
    bounds.size = (uint32_t)sizeof bounds;
    bounds.kept_answer_bytes = provided->kept_answer_bytes;
    if (!pair_make_bounded(made, NULL, &bounds)) {
        return 0;
    }
    made->importer.forgets = 1;
    made->importer.user = last;
    made->importer.on_record = keep_answered;
    made->exporter.on_record = provided->serve;
    CHECK(made->exporter.api->contract(made->exporter.engine, capability, provided->description, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made->importer.api->contract(made->importer.engine, capability, provided->description, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    provide(&made->exporter, &capability, provided);
    return pair_open(made, PAIR_SECRET, PAIR_SECRET) &&
           pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1);
}

/** Stands the provider, runs `use` on the caller's side and frees both engines, which must leave no block behind. */
static void leaves_no_block(const char *what, const served *provided, void (*use)(pair *made, const void *mirror)) {
    int64_t before = weivel_standard_memory_live_blocks();
    int64_t left;
    pair made;
    answered last = {0, 0};
    const void *mirror = NULL;
    CHECK(stand(&made, provided, &last));
    made.importer.api->stand_in(made.importer.engine, made.importer.mirrors[0], &mirror);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        use(&made, mirror);
    }
    pair_free(&made);
    left = weivel_standard_memory_live_blocks() - before;
    if (left != 0) {
        fprintf(stderr, "%s: %lld blocks left\n", what, (long long)left);
    }
    CHECK(left == 0);
}

/* A C caller. */

static weivel_standard_value_tree call_tree(const probe *mirror, const weivel_standard_value *value) {
    weivel_standard_value_tree tree;
    memset(&tree, 0, sizeof tree);
    tree.size = (uint32_t)sizeof tree;
    CHECK(mirror->tree(mirror->context, value, &tree, NULL) == WEIVEL_STATUS_OK);
    CHECK(values_equal(value, &tree.root));
    return tree;
}

static probe_reflection call_reflect(const probe *mirror, const probe_sample *sample) {
    probe_reflection reflection;
    memset(&reflection, 0, sizeof reflection);
    reflection.size = (uint32_t)sizeof reflection;
    CHECK(mirror->reflect(mirror->context, sample, &reflection, NULL) == WEIVEL_STATUS_OK);
    CHECK(samples_equal(sample, &reflection.sample));
    return reflection;
}

static weivel_standard_service_refusal call_refused(const probe *mirror) {
    weivel_standard_service_refusal refusal;
    const char *found = NULL;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    CHECK(mirror->find(mirror->context, "nothing found", NULL, 0, NULL, 0, &found, &refusal) ==
          WEIVEL_STATUS_REFUSED);
    CHECK(refusal.detail != NULL && strcmp(refusal.detail, "nothing found") == 0);
    return refusal;
}

static tally call_count(const releasing *mirror, uint64_t amount) {
    tally answer;
    memset(&answer, 0, sizeof answer);
    CHECK(mirror->count(mirror->context, amount, &answer) == WEIVEL_STATUS_OK);
    CHECK(answer.count == amount && answer.label != NULL && strcmp(answer.label, "counted") == 0);
    return answer;
}

static lease call_lend(const releasing *mirror) {
    lease answer;
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    CHECK(mirror->lend(mirror->context, 1, &answer) == WEIVEL_STATUS_OK);
    CHECK(answer.lent != NULL && answer.label != NULL && strcmp(answer.label, "lent") == 0);
    return answer;
}

static void releases_trees(pair *made, const void *definition) {
    static const weivel_standard_value nothing = {WEIVEL_STANDARD_VALUE_NULL, 0, 0, NULL, 0, NULL, NULL, 0};
    static const weivel_standard_value text = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "text", 4, NULL, NULL, 0};
    const weivel_standard_value *values[3] = {sample_tree(), &text, &nothing};
    const probe *mirror = definition;
    size_t at;
    (void)made;
    for (at = 0; at < 3; at++) {
        weivel_standard_value_tree tree = call_tree(mirror, values[at]);
        mirror->release_tree(mirror->context, &tree);
        CHECK(tree.storage == NULL);
    }
}

static void releases_structs(pair *made, const void *definition) {
    const probe *mirror = definition;
    probe_sample samples[2] = {full_sample(), empty_sample()};
    probe_node *chain = outline_chain(3);
    probe_outline copy;
    size_t at;
    (void)made;
    for (at = 0; at < 2; at++) {
        probe_reflection reflection = call_reflect(mirror, &samples[at]);
        mirror->release_reflection(mirror->context, &reflection);
    }
    memset(&copy, 0, sizeof copy);
    copy.size = (uint32_t)sizeof copy;
    CHECK(mirror->outline(mirror->context, chain, &copy, NULL) == WEIVEL_STATUS_OK);
    CHECK(outlines_equal(chain, &copy.root));
    mirror->release_outline(mirror->context, &copy);
    outline_free(chain);
}

static void releases_refusals_and_keeps_texts(pair *made, const void *definition) {
    const probe *mirror = definition;
    const char *keys[1] = {"kept"};
    const char *found = NULL;
    weivel_standard_service_refusal refusal = call_refused(mirror);
    (void)made;
    mirror->release_refusal(mirror->context, &refusal);
    CHECK(mirror->find(mirror->context, "nothing found", NULL, 0, NULL, 0, &found, NULL) == WEIVEL_STATUS_REFUSED);
    CHECK(mirror->find(mirror->context, "key", keys, 1, NULL, 0, &found, NULL) == WEIVEL_STATUS_OK);
    CHECK(found != NULL && strcmp(found, "kept") == 0);
}

static void releases_twice(pair *made, const void *definition) {
    const probe *mirror = definition;
    probe_sample sample = full_sample();
    weivel_standard_value_tree tree = call_tree(mirror, sample_tree());
    probe_reflection reflection = call_reflect(mirror, &sample);
    weivel_standard_service_refusal refusal = call_refused(mirror);
    size_t times;
    (void)made;
    for (times = 0; times < 2; times++) {
        mirror->release_tree(mirror->context, &tree);
        mirror->release_reflection(mirror->context, &reflection);
        mirror->release_refusal(mirror->context, &refusal);
    }
}

static void releases_after_the_end(pair *made, const void *definition) {
    const probe *mirror = definition;
    probe_sample sample = full_sample();
    weivel_standard_value_tree tree = call_tree(mirror, sample_tree());
    probe_reflection reflection = call_reflect(mirror, &sample);
    weivel_standard_service_refusal refusal = call_refused(mirror);
    pair_end(made);
    mirror->release_tree(mirror->context, &tree);
    mirror->release_reflection(mirror->context, &reflection);
    mirror->release_refusal(mirror->context, &refusal);
}

/** A count below the storage's offset and one above it: neither is the struct's size. */
static void releases_structs_without_a_size(pair *made, const void *definition) {
    static const uint64_t amounts[3] = {0, 1, 4096};
    const releasing *mirror = definition;
    size_t at;
    (void)made;
    for (at = 0; at < 3; at++) {
        tally answer = call_count(mirror, amounts[at]);
        mirror->release_tally(mirror->context, &answer);
        CHECK(answer.storage == NULL);
        mirror->release_tally(mirror->context, &answer);
    }
}

static void releases_structs_holding_a_definition(pair *made, const void *definition) {
    const releasing *mirror = definition;
    lease first = call_lend(mirror);
    lease second = call_lend(mirror);
    mirror->release_lease(mirror->context, &first);
    mirror->release_lease(mirror->context, &first);
    pair_end(made);
    mirror->release_lease(mirror->context, &second);
}

/** An answer never released is its consumer's one block; whatever else the engine kept of it goes with the engine. */
static void never_releases(pair *made, const void *definition) {
    const releasing *mirror = definition;
    lease lent = call_lend(mirror);
    tally counted = call_count(mirror, 1);
    pair_end(made);
    CHECK(lent.storage != NULL && counted.storage != NULL);
    weivel_standard_wire_storage_release(lent.storage);
    weivel_standard_wire_storage_release(counted.storage);
}

/** A caller answered REFUSED releases nothing, so the engine frees the tree it had already handed over. */
static void is_refused_past_what_a_stand_in_keeps(pair *made, const void *definition) {
    const releasing *mirror = definition;
    weivel_standard_value_tree tree;
    const char *name = NULL;
    (void)made;
    memset(&tree, 0, sizeof tree);
    tree.size = (uint32_t)sizeof tree;
    CHECK(mirror->weigh(mirror->context, 1, &tree, &name) == WEIVEL_STATUS_REFUSED);
    CHECK(tree.storage == NULL);
}

static void check_a_c_callers_answers_leave_no_block(void) {
    probe provider = a_probe();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = wire_probe_description();
    provided.definition = &provider;
    leaves_no_block("trees released", &provided, releases_trees);
    leaves_no_block("structs released", &provided, releases_structs);
    leaves_no_block("refusals released", &provided, releases_refusals_and_keeps_texts);
    leaves_no_block("answers released twice", &provided, releases_twice);
    leaves_no_block("answers released after the end", &provided, releases_after_the_end);
}

static void check_a_c_callers_stored_structs_leave_no_block(void) {
    releasing provider = a_releasing();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = releasing_description();
    provided.definition = &provider;
    leaves_no_block("structs without a size released", &provided, releases_structs_without_a_size);
    leaves_no_block("structs holding a definition released", &provided, releases_structs_holding_a_definition);
    leaves_no_block("answers never released", &provided, never_releases);
    provided.kept_answer_bytes = 1;
    leaves_no_block("a call refused past the kept bytes", &provided, is_refused_past_what_a_stand_in_keeps);
}

/* A binding's calls. */

typedef weivel_standard_wire_engine_outcome (*staged_caller)(pair_side *side, weivel_standard_wire_engine_area *area,
                                                             uint32_t operation, uint64_t *call);

static weivel_standard_wire_engine_outcome calls_the_mirror(pair_side *side, weivel_standard_wire_engine_area *area,
                                                            uint32_t operation, uint64_t *call) {
    return side->api->call(side->engine, area, side->mirrors[0], operation, 0, call);
}

/** Invokes the stand-in as the C definition it is, so the engine releases through it what it answered. */
static weivel_standard_wire_engine_outcome invokes_the_stand_in(pair_side *side, weivel_standard_wire_engine_area *area,
                                                                uint32_t operation, uint64_t *call) {
    const void *definition = NULL;
    side->api->stand_in(side->engine, side->mirrors[0], &definition);
    return side->api->invoke(side->engine, area, definition, wire_probe_description(), operation, call);
}

static weivel_standard_wire_buffer stage_inputs(pair_side *side, const weivel_standard_description *description,
                                                uint32_t operation, void *const *arguments) {
    weivel_standard_wire_contract *contract = contract_of(description);
    weivel_standard_wire_buffer staged;
    engine_staging staging;
    memset(&staged, 0, sizeof staged);
    staged.size = (uint32_t)sizeof staged;
    engine_staging_begin(&staging, ENGINE_OF(side->engine), NULL);
    CHECK(wire_staged_encode(contract, operation, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &staging.handles,
                             &staging.staged, NULL, &staged, NULL) == WEIVEL_STATUS_OK);
    engine_staging_end(&staging);
    weivel_standard_wire_contract_release(contract);
    return staged;
}

/** Calls with staged inputs and waits for the ANSWERED record. */
static answered call_staged(pair_side *side, const weivel_standard_description *description, staged_caller caller,
                            uint32_t operation, void *const *arguments) {
    weivel_standard_wire_buffer staged = stage_inputs(side, description, operation, arguments);
    weivel_standard_wire_engine_area area;
    answered last;
    uint32_t before = pair_records(side, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED);
    uint64_t call = 0;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged.bytes;
    area.in_capacity = staged.length;
    CHECK(caller(side, &area, operation, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(side, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, before + 1));
    weivel_standard_lock_acquire(side->lock);
    last = *(answered *)side->user;
    weivel_standard_lock_release(side->lock);
    weivel_standard_wire_buffer_release(&staged);
    return last;
}

static void answers_the_probe_staged(pair_side *side, staged_caller caller) {
    const weivel_standard_description *description = wire_probe_description();
    const weivel_standard_value *value = sample_tree();
    probe_sample sample = full_sample();
    const probe_sample *sample_pointer = &sample;
    const char *key = "nothing found";
    const char *const *keys = NULL;
    const uint8_t *bytes = NULL;
    size_t none = 0;
    void *tree_arguments[3] = {NULL, NULL, NULL};
    void *reflect_arguments[3] = {NULL, NULL, NULL};
    void *find_arguments[7] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL};
    tree_arguments[0] = &value;
    reflect_arguments[0] = &sample_pointer;
    find_arguments[0] = &key;
    find_arguments[1] = &keys;
    find_arguments[2] = &none;
    find_arguments[3] = &bytes;
    find_arguments[4] = &none;
    CHECK(call_staged(side, description, caller, PROBE_TREE, tree_arguments).status == WEIVEL_STATUS_OK);
    CHECK(call_staged(side, description, caller, PROBE_REFLECT, reflect_arguments).status == WEIVEL_STATUS_OK);
    CHECK(call_staged(side, description, caller, PROBE_FIND, find_arguments).status == WEIVEL_STATUS_REFUSED);
}

static void calls_the_probe_staged(pair *made, const void *definition) {
    (void)definition;
    answers_the_probe_staged(&made->importer, calls_the_mirror);
}

static void invokes_the_probe_staged(pair *made, const void *definition) {
    (void)definition;
    answers_the_probe_staged(&made->importer, invokes_the_stand_in);
}

static answered call_releasing_staged(pair_side *side, uint32_t operation) {
    uint64_t amount = 1;
    void *arguments[3] = {NULL, NULL, NULL};
    arguments[0] = &amount;
    return call_staged(side, releasing_description(), calls_the_mirror, operation, arguments);
}

static void calls_the_releasing_staged(pair *made, const void *definition) {
    pair_side *side = &made->importer;
    answered lent;
    (void)definition;
    CHECK(call_releasing_staged(side, RELEASING_COUNT).status == WEIVEL_STATUS_OK);
    CHECK(call_releasing_staged(side, RELEASING_WEIGH).status == WEIVEL_STATUS_OK);
    lent = call_releasing_staged(side, RELEASING_LEND);
    CHECK(lent.status == WEIVEL_STATUS_OK && lent.first_reference != 0);
    CHECK(side->api->release(side->engine, lent.first_reference, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(side->api->release(side->engine, lent.first_reference, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(call_releasing_staged(side, RELEASING_LEND).status == WEIVEL_STATUS_OK);
}

static void check_a_bindings_answers_leave_no_block(void) {
    probe provider = a_probe();
    releasing stored = a_releasing();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = wire_probe_description();
    provided.definition = &provider;
    leaves_no_block("staged answers", &provided, calls_the_probe_staged);
    leaves_no_block("staged answers of a stand-in invoked", &provided, invokes_the_probe_staged);
    provided.description = releasing_description();
    provided.definition = &stored;
    leaves_no_block("staged stored structs", &provided, calls_the_releasing_staged);
}

/* A binding's providers. */

static void releases_a_tree(pair *made, const void *definition) {
    const probe *mirror = definition;
    weivel_standard_value_tree tree = call_tree(mirror, sample_tree());
    (void)made;
    mirror->release_tree(mirror->context, &tree);
}

static void check_a_binding_served_answers_leave_no_block(void) {
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, serve_the_probe, 0};
    provided.description = wire_probe_description();
    leaves_no_block("answers served staged", &provided, releases_twice);
    provided.description = releasing_description();
    provided.serve = serve_the_lease;
    leaves_no_block("structs holding a definition served staged", &provided, releases_structs_holding_a_definition);
    provided.description = wire_probe_description();
    provided.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE;
    provided.serve = serve_a_tree_natively;
    leaves_no_block("trees served natively", &provided, releases_a_tree);
}

/* Memory running out on a call's way, and on its answer's. */

/** Past the allocations either side makes for one call, so the last failure of each sweep falls on nothing. */
#define MOST_ALLOCATIONS 48u

/** The allocation failing next where the case under way arms it, set before the call that meets it; 0 for none. */
static uint64_t fails_at;
static int fails_on_from_there;
static uint32_t statuses_seen;

static void run_out_of_memory(void) {
    if (fails_on_from_there) {
        weivel_standard_memory_fail_from(fails_at);
    } else {
        weivel_standard_memory_fail_at(fails_at);
    }
}

static void find_memory_again(void) {
    weivel_standard_memory_fail_at(0);
}

/** Each provider's answer is made on the pool thread that called it, so what it arms falls on its answer's way. */
static weivel_status lends_and_runs_out(void *context, uint64_t amount, lease *answer) {
    weivel_status status = lends(context, amount, answer);
    run_out_of_memory();
    return status;
}

static weivel_status counts_and_runs_out(void *context, uint64_t amount, tally *answer) {
    weivel_status status = counts(context, amount, answer);
    run_out_of_memory();
    return status;
}

static weivel_status weighs_and_runs_out(void *context, uint64_t amount, weivel_standard_value_tree *tree,
                                         const char **name) {
    weivel_status status = weighs(context, amount, tree, name);
    run_out_of_memory();
    return status;
}

static weivel_status finds_and_runs_out(void *context, const char *key, const char *const *keys, size_t key_count,
                                        const uint8_t *bytes, size_t length, const char **found,
                                        weivel_standard_service_refusal *refusal) {
    weivel_status status = finds(context, key, keys, key_count, bytes, length, found, refusal);
    run_out_of_memory();
    return status;
}

/** An answer the engine had no memory to stage waits for the binding to answer again. */
static void serve_the_lease_and_run_out(pair_side *side, const uint8_t *record) {
    staged_answer staged = {{0}, 0};
    weivel_standard_wire_engine_area area;
    uint64_t call = wire_get_u64(record + 8);
    weivel_standard_wire_engine_outcome outcome;
    if (wire_get_u32(record) != WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        return;
    }
    stage_the_lease(side, &staged);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged.bytes;
    area.in_capacity = staged.length;
    run_out_of_memory();
    outcome = side->api->answer(side->engine, &area, call, WEIVEL_STATUS_OK);
    find_memory_again();
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) {
        outcome = side->api->answer(side->engine, &area, call, WEIVEL_STATUS_OK);
    }
    CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** The caller is answered, told out of memory, or refused by a connection that ended; nothing else. */
static void is_answered(uint32_t status) {
    CHECK(status == WEIVEL_STATUS_OK || status == WEIVEL_STATUS_OUT_OF_MEMORY || status == WEIVEL_STATUS_REFUSED);
    statuses_seen |= status <= WEIVEL_STATUS_OUT_OF_MEMORY ? 1u << status : 0;
}

static uint32_t lends_once(const releasing *mirror) {
    lease lent;
    uint32_t status;
    memset(&lent, 0, sizeof lent);
    lent.size = (uint32_t)sizeof lent;
    status = (uint32_t)mirror->lend(mirror->context, 1, &lent);
    CHECK(status != WEIVEL_STATUS_OK || (lent.label != NULL && strcmp(lent.label, "lent") == 0));
    mirror->release_lease(mirror->context, &lent);
    return status;
}

static uint32_t counts_once(const releasing *mirror) {
    tally counted;
    uint32_t status;
    memset(&counted, 0, sizeof counted);
    status = (uint32_t)mirror->count(mirror->context, 9, &counted);
    CHECK(status != WEIVEL_STATUS_OK || (counted.count == 9 && strcmp(counted.label, "counted") == 0));
    mirror->release_tally(mirror->context, &counted);
    return status;
}

static uint32_t weighs_once(const releasing *mirror) {
    weivel_standard_value_tree tree;
    const char *name = NULL;
    uint32_t status;
    memset(&tree, 0, sizeof tree);
    tree.size = (uint32_t)sizeof tree;
    status = (uint32_t)mirror->weigh(mirror->context, 1, &tree, &name);
    CHECK(status != WEIVEL_STATUS_OK || (values_equal(sample_tree(), &tree.root) && strcmp(name, "weighed") == 0));
    mirror->release_tree(mirror->context, &tree);
    return status;
}

static void is_answered_a_lease(pair *made, const void *definition) {
    (void)made;
    is_answered(lends_once(definition));
}

static void is_answered_a_count(pair *made, const void *definition) {
    (void)made;
    is_answered(counts_once(definition));
}

static void is_answered_a_tree(pair *made, const void *definition) {
    (void)made;
    is_answered(weighs_once(definition));
}

static void is_answered_a_refusal(pair *made, const void *definition) {
    const probe *mirror = definition;
    weivel_standard_service_refusal refusal;
    const char *found = NULL;
    uint32_t status;
    (void)made;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    status = (uint32_t)mirror->find(mirror->context, "nothing found", NULL, 0, NULL, 0, &found, &refusal);
    CHECK(status == WEIVEL_STATUS_REFUSED || status == WEIVEL_STATUS_OUT_OF_MEMORY);
    is_answered(status);
    mirror->release_refusal(mirror->context, &refusal);
}

/** The calling thread runs out: making the call, or releasing what it was answered. */
static void calls_and_runs_out(pair *made, const void *definition) {
    uint32_t status;
    (void)made;
    run_out_of_memory();
    status = lends_once(definition);
    find_memory_again();
    is_answered(status);
}

static void counts_and_runs_out_calling(pair *made, const void *definition) {
    uint32_t status;
    (void)made;
    run_out_of_memory();
    status = counts_once(definition);
    find_memory_again();
    is_answered(status);
}

/** The records the side's drain did not take yet, once it had time to take them. */
static uint32_t records_waiting(pair_side *side) {
    uint32_t pending = 1;
    unsigned tries;
    for (tries = 0; tries < 1000 && pending > 0; tries++) {
        sleep_milliseconds(1);
        pending = engine_pending(ENGINE_OF(side->engine));
    }
    return pending;
}

static void run_out_while_fed(pair_side *side, int fed) {
    (void)side;
    if (fed) {
        find_memory_again();
    } else {
        run_out_of_memory();
    }
}

static void is_answered_while_the_provider_reads(pair *made, const void *definition) {
    pair_watch_feeds(&made->exporter, run_out_while_fed);
    is_answered(lends_once(definition));
    pair_end(made);
}

static void is_answered_while_the_caller_reads(pair *made, const void *definition) {
    pair_watch_feeds(&made->importer, run_out_while_fed);
    is_answered(lends_once(definition));
    pair_end(made);
}

/** A binding's call answers an ANSWERED record, or was refused at once and none follows, not even after the end. */
static void is_answered_staged(pair_side *side, const void *definition, uint32_t operation, int runs_out_calling) {
    uint64_t amount = 1;
    void *arguments[3] = {NULL, NULL, NULL};
    weivel_standard_wire_buffer staged;
    weivel_standard_wire_engine_area area;
    weivel_standard_wire_engine_outcome outcome;
    uint32_t before = pair_records(side, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED);
    uint64_t call = 0;
    arguments[0] = &amount;
    staged = stage_inputs(side, releasing_description(), operation, arguments);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged.bytes;
    area.in_capacity = staged.length;
    if (runs_out_calling) {
        run_out_of_memory();
    }
    outcome = definition == NULL ? side->api->call(side->engine, &area, side->mirrors[0], operation, 0, &call)
                                 : side->api->invoke(side->engine, &area, definition, releasing_description(),
                                                     operation, &call);
    find_memory_again();
    weivel_standard_wire_buffer_release(&staged);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) {
        is_answered(WEIVEL_STATUS_OUT_OF_MEMORY);
        CHECK(records_waiting(side) == 0);
        CHECK(pair_records(side, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) == before);
        return;
    }
    CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(side, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, before + 1));
    weivel_standard_lock_acquire(side->lock);
    is_answered(((answered *)side->user)->status);
    weivel_standard_lock_release(side->lock);
}

static void a_binding_is_answered_while_it_reads(pair *made, const void *definition) {
    (void)definition;
    pair_watch_feeds(&made->importer, run_out_while_fed);
    is_answered_staged(&made->importer, NULL, RELEASING_WEIGH, 0);
    pair_end(made);
}

static void a_binding_runs_out_calling(pair *made, const void *definition) {
    (void)definition;
    is_answered_staged(&made->importer, NULL, RELEASING_LEND, 1);
}

static releasing a_releasing_running_out(void) {
    releasing made = a_releasing();
    made.lend = lends_and_runs_out;
    made.count = counts_and_runs_out;
    made.weigh = weighs_and_runs_out;
    return made;
}

static void a_binding_invokes_what_runs_out(pair *made, const void *definition) {
    static releasing local;
    (void)definition;
    local = a_releasing_running_out();
    is_answered_staged(&made->importer, &local, RELEASING_COUNT, 0);
}

/** Every allocation in turn fails, alone and then with all after it, where `use` or its provider arms it. */
static void answers_whatever_fails(const char *what, const served *provided,
                                   void (*use)(pair *made, const void *mirror), uint32_t last_status) {
    for (fails_on_from_there = 0; fails_on_from_there < 2; fails_on_from_there++) {
        statuses_seen = 0;
        for (fails_at = 1; fails_at <= MOST_ALLOCATIONS; fails_at++) {
            char named[128];
            snprintf(named, sizeof named, "%s, allocation %u failing%s", what, (unsigned)fails_at,
                     fails_on_from_there ? " and all after it" : "");
            leaves_no_block(named, provided, use);
        }
        CHECK((statuses_seen & (1u << last_status)) != 0);
        CHECK((statuses_seen & ~(1u << last_status)) != 0 || last_status == WEIVEL_STATUS_REFUSED);
    }
    fails_at = 0;
}

static void check_an_answer_without_memory_never_leaves_its_caller_waiting(void) {
    releasing provider = a_releasing_running_out();
    probe refusing = a_probe();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = releasing_description();
    provided.definition = &provider;
    answers_whatever_fails("a tally", &provided, is_answered_a_count, WEIVEL_STATUS_OK);
    answers_whatever_fails("a lease", &provided, is_answered_a_lease, WEIVEL_STATUS_OK);
    answers_whatever_fails("a tree", &provided, is_answered_a_tree, WEIVEL_STATUS_OK);
    refusing.find = finds_and_runs_out;
    provided.description = wire_probe_description();
    provided.definition = &refusing;
    answers_whatever_fails("a refusal", &provided, is_answered_a_refusal, WEIVEL_STATUS_REFUSED);
}

static void check_a_staged_answer_without_memory_never_leaves_its_caller_waiting(void) {
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, serve_the_lease_and_run_out, 0};
    provided.description = releasing_description();
    answers_whatever_fails("a lease served staged", &provided, is_answered_a_lease, WEIVEL_STATUS_OK);
}

static void check_a_call_without_memory_never_waits(void) {
    releasing provider = a_releasing();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = releasing_description();
    provided.definition = &provider;
    answers_whatever_fails("a lease called for", &provided, calls_and_runs_out, WEIVEL_STATUS_OK);
    answers_whatever_fails("a tally called for", &provided, counts_and_runs_out_calling, WEIVEL_STATUS_OK);
    answers_whatever_fails("a call read", &provided, is_answered_while_the_provider_reads, WEIVEL_STATUS_OK);
    answers_whatever_fails("an answer read", &provided, is_answered_while_the_caller_reads, WEIVEL_STATUS_OK);
}

static void check_a_bindings_call_without_memory_is_answered(void) {
    releasing provider = a_releasing();
    served provided = {NULL, NULL, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, NULL, 0};
    provided.description = releasing_description();
    provided.definition = &provider;
    answers_whatever_fails("a binding's answer read", &provided, a_binding_is_answered_while_it_reads,
                           WEIVEL_STATUS_OK);
    answers_whatever_fails("a binding's call", &provided, a_binding_runs_out_calling, WEIVEL_STATUS_OK);
    answers_whatever_fails("a binding's invoke", &provided, a_binding_invokes_what_runs_out, WEIVEL_STATUS_OK);
}

#define CASE_DEADLINE 60000u

int main(void) {
    check_a_c_callers_answers_leave_no_block();
    check_a_c_callers_stored_structs_leave_no_block();
    check_a_bindings_answers_leave_no_block();
    check_a_binding_served_answers_leave_no_block();
    run_case("an answer without memory", check_an_answer_without_memory_never_leaves_its_caller_waiting,
             CASE_DEADLINE);
    run_case("a staged answer without memory", check_a_staged_answer_without_memory_never_leaves_its_caller_waiting,
             CASE_DEADLINE);
    run_case("a call without memory", check_a_call_without_memory_never_waits, CASE_DEADLINE);
    run_case("a binding's call without memory", check_a_bindings_call_without_memory_is_answered, CASE_DEADLINE);
    return check_summary("wire_release_test");
}
