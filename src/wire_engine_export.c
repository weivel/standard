#include "wire_engine_internal.h"

#include "allocation.h"
#include "report.h"
#include "sized.h"
#include "wire_bytes.h"

#include <string.h>

/**
 * @file
 * What this program knows and serves: the contracts handed in, the exports of the plan, their providers, the list
 * and its updates, and when a withdrawn provider is idle.
 */

#define PROVIDER_FIRST_SHAPE (offsetof(weivel_standard_wire_engine_provider, token) + sizeof(uint64_t))

static char *copy_text(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text) + 1;
    copy = weivel_standard_memory_allocate(length);
    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

static engine_contract *contract_named(engine *engine, const char *capability) {
    engine_contract *contract;
    for (contract = engine->contracts; contract != NULL; contract = contract->next) {
        if (strcmp(contract->capability, capability) == 0) {
            return contract;
        }
    }
    return NULL;
}

/**
 * 1 when an operation answers a held answer beside another answer reaching a definition, which this engine refuses:
 * the codec names a part's definitions in order but hands a held answer's id apart from them, so the definitions
 * cannot be told to one answer or the other, and both sides must count the same ones.
 */
static int answers_two_definition_holders(const weivel_standard_wire_contract *wire, size_t operation) {
    const weivel_standard_described_operation *described =
        &weivel_standard_wire_contract_description(wire)->operations[operation];
    size_t held = 0;
    size_t reaching = 0;
    size_t at;
    for (at = 1; at < described->parameter_count; at++) {
        if (described->parameters[at].role != (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            continue;
        }
        if (weivel_standard_wire_answer_is_held(wire, operation, at - 1)) {
            held++;
        } else if (described->parameters[at].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_DEFINITION ||
                   (described->parameters[at].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_POINTER &&
                    weivel_standard_wire_contract_reaches_definitions(wire))) {
            reaching++;
        }
    }
    return held > 1 || (held == 1 && reaching > 0);
}

static engine_outcome refuse_contract(weivel_standard_refusal *refusal, const char *detail) {
    if (refusal != NULL && !weivel_standard_refusal_is_unusable(refusal)) {
        weivel_standard_refuse_call(refusal, detail, "split the answers into operations of their own");
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_contract_call(weivel_standard_wire_engine *handle, const char *capability,
                                    const weivel_standard_description *description,
                                    weivel_standard_refusal *refusal) {
    engine *engine = ENGINE_OF(handle);
    weivel_standard_wire_contract *wire = NULL;
    engine_contract *made;
    size_t at;
    weivel_status status;
    if (engine == NULL || capability == NULL || description == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    status = weivel_standard_wire_contract_make(description, &wire, refusal);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (status != WEIVEL_STATUS_OK) {
        return status == WEIVEL_STATUS_REFUSED ? WEIVEL_STANDARD_WIRE_ENGINE_REFUSED
                                               : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    for (at = 0; at < description->operation_count; at++) {
        if (answers_two_definition_holders(wire, at)) {
            weivel_standard_wire_contract_release(wire);
            return refuse_contract(refusal, "an operation answers a held answer beside another answer reaching a "
                                            "definition, which this engine cannot count apart");
        }
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL || weivel_standard_wire_fingerprint(description, made->fingerprint, NULL) != WEIVEL_STATUS_OK) {
        weivel_standard_memory_release(made);
        weivel_standard_wire_contract_release(wire);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    made->capability = copy_text(capability);
    made->shape = engine_shape_of(engine, description, wire, 0);
    made->operation_count = (uint32_t)description->operation_count;
    if (made->capability == NULL || made->shape == NULL) {
        weivel_standard_memory_release(made->capability);
        weivel_standard_memory_release(made);
        weivel_standard_wire_contract_release(wire);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    weivel_standard_lock_acquire(engine->registry);
    if (made->shape->owned_wire == NULL && made->shape->wire == wire) {
        made->shape->owned_wire = wire;
    } else if (made->shape->wire != wire) {
        weivel_standard_wire_contract_release(wire);
    }
    if (contract_named(engine, capability) != NULL) {
        weivel_standard_lock_release(engine->registry);
        weivel_standard_memory_release(made->capability);
        weivel_standard_memory_release(made);
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    made->next = engine->contracts;
    engine->contracts = made;
    weivel_standard_lock_release(engine->registry);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_contract *engine_contract_for(engine *engine, const char *capability) {
    engine_contract *contract;
    weivel_standard_lock_acquire(engine->registry);
    contract = contract_named(engine, capability);
    weivel_standard_lock_release(engine->registry);
    return contract;
}

engine_outcome engine_export_call(weivel_standard_wire_engine *handle, const weivel_standard_host_export *planned,
                                  uint64_t *export_id) {
    engine *engine = ENGINE_OF(handle);
    engine_export *made;
    size_t at;
    if (engine == NULL || planned == NULL || export_id == NULL ||
        (planned->capability_count > 0 && planned->capabilities == NULL)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    made->capabilities = weivel_standard_memory_allocate_zeroed(
        planned->capability_count == 0 ? 1 : planned->capability_count, sizeof(char *));
    for (at = 0; made->capabilities != NULL && at < planned->capability_count; at++) {
        made->capabilities[at] = copy_text(planned->capabilities[at]);
        if (made->capabilities[at] == NULL) {
            break;
        }
        made->capability_count++;
    }
    if (made->capabilities == NULL || made->capability_count != planned->capability_count) {
        for (at = 0; made->capabilities != NULL && at < made->capability_count; at++) {
            weivel_standard_memory_release(made->capabilities[at]);
        }
        weivel_standard_memory_release(made->capabilities);
        weivel_standard_memory_release(made);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    made->id = engine_next_id(engine);
    weivel_standard_lock_acquire(engine->registry);
    made->next = engine->exports;
    engine->exports = made;
    weivel_standard_lock_release(engine->registry);
    *export_id = made->id;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_export *engine_export_of(engine *engine, uint64_t id) {
    engine_export *export;
    weivel_standard_lock_acquire(engine->registry);
    for (export = engine->exports; export != NULL && export->id != id; export = export->next) {
    }
    weivel_standard_lock_release(engine->registry);
    return export;
}

static int exports_capability(const engine_export *export, const char *capability) {
    size_t at;
    for (at = 0; at < export->capability_count; at++) {
        if (strcmp(export->capabilities[at], capability) == 0) {
            return 1;
        }
    }
    return 0;
}

static int fill_offered(engine_provider *provider) {
    size_t length = (provider->contract->operation_count + 7u) / 8u;
    provider->offered_length = length;
    provider->offered = weivel_standard_memory_allocate_zeroed(length == 0 ? 1 : length, 1);
    if (provider->offered == NULL) {
        return 0;
    }
    if (provider->serving == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE) {
        return weivel_standard_wire_offered(provider->contract->shape->description, provider->definition,
                                            provider->offered, length) == WEIVEL_STATUS_OK;
    }
    memset(provider->offered, 0xFF, length);
    if (provider->contract->operation_count % 8 != 0) {
        provider->offered[length - 1] = (uint8_t)((1u << (provider->contract->operation_count % 8)) - 1u);
    }
    return 1;
}

static void free_provider(engine_provider *provider) {
    weivel_standard_memory_release(provider->import_name);
    weivel_standard_memory_release(provider->identity);
    weivel_standard_memory_release(provider->offered);
    weivel_standard_memory_release(provider);
}

static engine_outcome make_provider(engine *engine, engine_export *export,
                                    const weivel_standard_wire_engine_provider *read, const char *capability,
                                    const void *definition, engine_provider **made) {
    engine_provider *provider;
    if (capability == NULL || read->import_name == NULL || read->identity == NULL || capability[0] == 0 ||
        read->import_name[0] == 0 || read->identity[0] == 0 || !exports_capability(export, capability)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (read->serving != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE &&
        read->serving != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST &&
        read->serving != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (read->serving == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE && definition == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    provider = weivel_standard_memory_allocate_zeroed(1, sizeof *provider);
    if (provider == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    provider->contract = engine_contract_for(engine, capability);
    if (provider->contract == NULL) {
        free_provider(provider);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    provider->export = export;
    provider->serving = read->serving;
    provider->definition = definition;
    provider->token = read->token;
    provider->import_name = copy_text(read->import_name);
    provider->identity = copy_text(read->identity);
    if (provider->import_name == NULL || provider->identity == NULL || !fill_offered(provider)) {
        free_provider(provider);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    provider->id = engine_next_id(engine);
    *made = provider;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* The list's bytes. */

static void put_entry(weivel_standard_wire_buffer *buffer, const engine_provider *provider) {
    engine_put_text(buffer, provider->contract->capability);
    engine_put_text(buffer, provider->import_name);
    engine_put_text(buffer, provider->identity);
    engine_put_bytes(buffer, provider->contract->fingerprint, WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES);
    engine_put_u32(buffer, provider->contract->operation_count);
    engine_put_bytes(buffer, provider->offered, provider->offered_length);
}

typedef enum listing { LISTED, LISTED_ALREADY, LISTING_OUT_OF_MEMORY } listing;

/** Appends a provider to a connection's listed ones, as the last. The caller holds the lock. */
static listing list_provider(engine_connection *connection, engine_provider *provider) {
    size_t at;
    engine_provider **listed;
    uint32_t *withdrawn;
    for (at = 0; at < connection->listed_count; at++) {
        if (connection->listed[at] == provider) {
            return LISTED_ALREADY;
        }
    }
    listed = weivel_standard_memory_reallocate(connection->listed, (connection->listed_count + 1) * sizeof *listed);
    if (listed == NULL) {
        return LISTING_OUT_OF_MEMORY;
    }
    connection->listed = listed;
    withdrawn = weivel_standard_memory_reallocate(connection->listed_withdrawn,
                                                  (connection->listed_count + 1) * sizeof *withdrawn);
    if (withdrawn == NULL) {
        return LISTING_OUT_OF_MEMORY;
    }
    connection->listed_withdrawn = withdrawn;
    listed[connection->listed_count] = provider;
    withdrawn[connection->listed_count] = 0;
    connection->listed_count++;
    return LISTED;
}

static int is_withdrawn(engine *engine, const engine_provider *provider) {
    int withdrawn;
    weivel_standard_lock_acquire(engine->counts);
    withdrawn = provider->withdrawn != 0;
    weivel_standard_lock_release(engine->counts);
    return withdrawn;
}

#define LIST_MOST_PROVIDERS 1024u

/**
 * Lists what the export provides; 0 when out of memory. Under the registry lock and the connection's, so a provider
 * registered meanwhile is either in the list or added after it.
 */
static int list_export(engine *engine, engine_connection *connection) {
    engine_provider *provider;
    connection->list_sent = 1;
    for (provider = engine->providers; provider != NULL && connection->listed_count < LIST_MOST_PROVIDERS;
         provider = provider->next) {
        if (provider->export == connection->export && !is_withdrawn(engine, provider) &&
            list_provider(connection, provider) == LISTING_OUT_OF_MEMORY) {
            return 0;
        }
    }
    return 1;
}

static engine_sent send_listed(engine_connection *connection) {
    weivel_standard_wire_buffer frame;
    size_t at;
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_LIST, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u32(&frame, WEIVEL_STANDARD_WIRE_VERSION);
    engine_put_u32(&frame, (uint32_t)connection->listed_count);
    for (at = 0; at < connection->listed_count; at++) {
        put_entry(&frame, connection->listed[at]);
    }
    return engine_send_locked(connection, &frame, 0);
}

void engine_send_list(engine_connection *connection) {
    engine *engine = connection->engine;
    engine_sent sent = ENGINE_SENT_QUEUED;
    weivel_standard_lock_acquire(engine->registry);
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state != STATE_ENDED) {
        sent = list_export(engine, connection) ? send_listed(connection) : ENGINE_SENT_LOST;
    }
    weivel_standard_lock_release(engine->registry);
    weivel_standard_lock_release(connection->lock);
    engine_settle_sent(connection, sent);
}

/** Lists every capability of a provider in one LIST_UPDATE, so it adds a whole provider. Under the connection's lock. */
static engine_sent add_group(engine_connection *connection, const engine_provider_group *group) {
    weivel_standard_wire_buffer frame;
    size_t before = connection->listed_count;
    listing listed = LISTED;
    size_t at;
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_LIST_UPDATE, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u32(&frame, 0);
    engine_put_u32(&frame, (uint32_t)group->member_count);
    for (at = 0; at < group->member_count && listed == LISTED; at++) {
        engine_put_u32(&frame, (uint32_t)connection->listed_count);
        listed = list_provider(connection, group->members[at]);
        put_entry(&frame, group->members[at]);
    }
    if (listed == LISTED) {
        return engine_send_locked(connection, &frame, 0);
    }
    connection->listed_count = before;
    weivel_standard_wire_buffer_release(&frame);
    return listed == LISTED_ALREADY ? ENGINE_SENT_QUEUED : ENGINE_SENT_LOST;
}

static int lists_member(const engine_connection *connection, size_t at, const engine_provider_group *group) {
    return connection->listed[at]->group == group && !connection->listed_withdrawn[at];
}

/**
 * Withdraws every member of a group the connection lists in ONE LIST_UPDATE, so a provider goes whole, counting each
 * member the connection must answer for before the frame can be answered. Under the connection's lock.
 */
static engine_sent withdraw_listed(engine_connection *connection, const engine_provider_group *group) {
    engine *engine = connection->engine;
    weivel_standard_wire_buffer frame;
    uint32_t count = 0;
    size_t at;
    for (at = 0; at < connection->listed_count; at++) {
        count += (uint32_t)lists_member(connection, at, group);
    }
    if (count == 0) {
        return ENGINE_SENT_QUEUED;
    }
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_LIST_UPDATE, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u32(&frame, count);
    for (at = 0; at < connection->listed_count; at++) {
        if (lists_member(connection, at, group)) {
            connection->listed_withdrawn[at] = 1;
            weivel_standard_lock_acquire(engine->counts);
            connection->listed[at]->listing++;
            weivel_standard_lock_release(engine->counts);
            engine_put_u32(&frame, (uint32_t)at);
        }
    }
    engine_put_u32(&frame, 0);
    return engine_send_locked(connection, &frame, 0);
}

/**
 * Withdraws whatever the connection still lists under the group's name: the export serves one live provider of a name,
 * so it is one whose withdrawal has not reached this connection yet. Under the connection's lock.
 */
static engine_sent withdraw_namesake(engine_connection *connection, const engine_provider_group *group) {
    size_t at;
    for (at = 0; at < connection->listed_count; at++) {
        const engine_provider *listed = connection->listed[at];
        if (listed->group != group && !connection->listed_withdrawn[at] &&
            strcmp(listed->import_name, group->members[0]->import_name) == 0) {
            return withdraw_listed(connection, listed->group);
        }
    }
    return ENGINE_SENT_QUEUED;
}

/** Adds a provider after withdrawing its namesake; the first frame to need a writer says so for both. */
static engine_sent replace_group(engine_connection *connection, const engine_provider_group *group) {
    engine_sent withdrawn = withdraw_namesake(connection, group);
    engine_sent added = withdrawn == ENGINE_SENT_LOST ? ENGINE_SENT_LOST : add_group(connection, group);
    return added == ENGINE_SENT_QUEUED ? withdrawn : added;
}

/** Adds a provider to a connection past its list; one still before it lists the provider with the rest. */
static void add_to_connection(engine_connection *connection, const engine_provider_group *group) {
    engine_sent sent = ENGINE_SENT_QUEUED;
    weivel_standard_lock_acquire(connection->lock);
    if (connection->list_sent && connection->state != STATE_ENDED) {
        sent = replace_group(connection, group);
    }
    weivel_standard_lock_release(connection->lock);
    engine_settle_sent(connection, sent);
}

/**
 * 1 when a provider of the export not yet withdrawn has the import name, whatever its identity: a provider is known by
 * its import name alone, as the core knows a plugin. Under the registry lock.
 */
static int names_a_live_provider(engine *engine, const engine_export *export, const char *import_name) {
    engine_provider *provider;
    int named = 0;
    for (provider = engine->providers; provider != NULL && !named; provider = provider->next) {
        if (provider->export == export && strcmp(provider->import_name, import_name) == 0) {
            weivel_standard_lock_acquire(engine->counts);
            named = !provider->withdrawn;
            weivel_standard_lock_release(engine->counts);
        }
    }
    return named;
}

/** 1 when `capabilities` names one capability twice. */
static int names_a_capability_twice(const char *const *capabilities, size_t count) {
    size_t at;
    size_t other;
    for (at = 0; at < count; at++) {
        for (other = at + 1; other < count; other++) {
            if (capabilities[at] != NULL && capabilities[other] != NULL &&
                strcmp(capabilities[at], capabilities[other]) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

static void free_group(engine_provider_group *group) {
    size_t at;
    for (at = 0; at < group->member_count; at++) {
        free_provider(group->members[at]);
    }
    weivel_standard_memory_release(group->idle_record);
    weivel_standard_memory_release(group->members);
    weivel_standard_memory_release(group);
}

/** Makes the group of every capability `read` names, each a member of its own. */
static engine_outcome make_group(engine *engine, engine_export *export, const weivel_standard_wire_engine_provider *read,
                                 engine_provider_group **made) {
    size_t count = read->capability_count == 0 ? 1 : read->capability_count;
    engine_provider_group *group;
    engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    if (read->capability_count > 0 && (read->capabilities == NULL || names_a_capability_twice(read->capabilities, count) ||
                                       (read->serving == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE &&
                                        read->definitions == NULL))) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    group = weivel_standard_memory_allocate_zeroed(1, sizeof *group);
    if (group == NULL || (group->members = weivel_standard_memory_allocate_zeroed(count, sizeof *group->members)) == NULL) {
        weivel_standard_memory_release(group);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    while (group->member_count < count && outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        size_t at = group->member_count;
        const char *capability = read->capability_count == 0 ? read->capability : read->capabilities[at];
        const void *definition = read->capability_count == 0 ? read->definition
                                 : read->definitions == NULL ? NULL
                                                             : read->definitions[at];
        outcome = make_provider(engine, export, read, capability, definition, &group->members[at]);
        if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            group->members[at]->group = group;
            group->members[at]->capability_index = (uint32_t)at;
            group->member_count++;
        }
    }
    group->id = engine_next_id(engine);
    group->idle_record = engine_record_make_u64(NULL, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, group->id);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE && group->idle_record == NULL) {
        outcome = WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        free_group(group);
        return outcome;
    }
    *made = group;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** Appends the group's members to the registry; REFUSED when the export serves a live provider of the same name. */
static engine_outcome registers_group(engine *engine, engine_export *export, engine_provider_group *group) {
    engine_provider **link = &engine->providers;
    size_t at;
    weivel_standard_lock_acquire(engine->registry);
    if (names_a_live_provider(engine, export, group->members[0]->import_name)) {
        weivel_standard_lock_release(engine->registry);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    while (*link != NULL) {
        link = &(*link)->next;
    }
    for (at = 0; at < group->member_count; at++) {
        *link = group->members[at];
        link = &group->members[at]->next;
    }
    weivel_standard_lock_release(engine->registry);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_provide_call(weivel_standard_wire_engine *handle, uint64_t export_id,
                                   const weivel_standard_wire_engine_provider *provider, uint64_t *provider_id) {
    engine *engine = ENGINE_OF(handle);
    weivel_standard_wire_engine_provider read;
    engine_export *export;
    engine_provider_group *made = NULL;
    engine_connection *connection = NULL;
    engine_outcome outcome;
    if (engine == NULL || provider == NULL || provider_id == NULL || provider->size < PROVIDER_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, provider);
    export = engine_export_of(engine, export_id);
    if (export == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = make_group(engine, export, &read, &made);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        outcome = registers_group(engine, export, made);
        if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            free_group(made);
        }
    }
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return outcome;
    }
    while ((connection = engine_next_connection(engine, export, connection)) != NULL) {
        add_to_connection(connection, made);
    }
    *provider_id = made->id;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void withdraw_from_connection(engine_connection *connection, const engine_provider_group *group) {
    engine_sent sent = ENGINE_SENT_QUEUED;
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state != STATE_ENDED) {
        sent = withdraw_listed(connection, group);
    }
    weivel_standard_lock_release(connection->lock);
    engine_settle_sent(connection, sent);
}

/** The provider group a host names by `id`, or NULL. */
static engine_provider_group *group_of(engine *engine, uint64_t id) {
    engine_provider *provider;
    weivel_standard_lock_acquire(engine->registry);
    for (provider = engine->providers; provider != NULL && provider->group->id != id; provider = provider->next) {
    }
    weivel_standard_lock_release(engine->registry);
    return provider == NULL ? NULL : provider->group;
}

int engine_provider_token(weivel_standard_wire_engine *handle, uint64_t provider, uint64_t *token) {
    engine *engine = ENGINE_OF(handle);
    engine_provider *found;
    weivel_standard_lock_acquire(engine->registry);
    for (found = engine->providers; found != NULL && found->group->id != provider; found = found->next) {
    }
    if (found != NULL) {
        *token = found->token;
    }
    weivel_standard_lock_release(engine->registry);
    return found != NULL;
}

/** Marks every member withdrawn unless the first already is; 0 when another withdrawal came first. */
static int marks_withdrawn(engine *engine, engine_provider_group *group) {
    size_t at;
    int first;
    weivel_standard_lock_acquire(engine->counts);
    first = group->members[0]->withdrawn == 0;
    for (at = 0; first && at < group->member_count; at++) {
        group->members[at]->withdrawn = 1;
    }
    weivel_standard_lock_release(engine->counts);
    return first;
}

/** Withdraws the group from every connection that listed it, starting each listed member's withdrawal deadline. */
static void withdraw_group(engine *engine, engine_provider_group *group) {
    engine_connection *connection = NULL;
    size_t at;
    int64_t now;
    while ((connection = engine_next_connection(engine, group->members[0]->export, connection)) != NULL) {
        withdraw_from_connection(connection, group);
    }
    weivel_standard_lock_acquire(engine->registry);
    now = engine->now;
    weivel_standard_lock_release(engine->registry);
    weivel_standard_lock_acquire(engine->counts);
    for (at = 0; at < group->member_count; at++) {
        engine_provider *provider = group->members[at];
        if (engine->withdrawal_milliseconds != UINT32_MAX && provider->listing > 0) {
            provider->withdrawal_deadline = now + (int64_t)engine->withdrawal_milliseconds;
        }
    }
    weivel_standard_lock_release(engine->counts);
}

engine_outcome engine_withdraw_call(weivel_standard_wire_engine *handle, uint64_t provider_id) {
    engine *engine = ENGINE_OF(handle);
    engine_provider_group *group;
    size_t at;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    group = group_of(engine, provider_id);
    if (group == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (!marks_withdrawn(engine, group)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (engine_pause_at != NULL) {
        engine_pause_at(engine, ENGINE_PAUSE_WITHDRAWING);
    }
    withdraw_group(engine, group);
    engine_announce_deadline(engine);
    for (at = 0; at < group->member_count; at++) {
        engine_check_idle(engine, group->members[at]);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

void engine_provider_count(engine *engine, engine_provider *provider, int64_t change) {
    weivel_standard_lock_acquire(engine->counts);
    provider->in_flight = (uint64_t)((int64_t)provider->in_flight + change);
    weivel_standard_lock_release(engine->counts);
    if (change < 0) {
        engine_check_idle(engine, provider);
    }
}

/** 1 when no connection keeps a handle or a held answer the provider made. */
static int holds_nothing_of(engine *engine, engine_provider *provider) {
    engine_connection *connection;
    int holds = 0;
    weivel_standard_lock_acquire(engine->registry);
    for (connection = engine->connections; connection != NULL && !holds; connection = connection->next) {
        engine_entry *entry;
        weivel_standard_lock_acquire(connection->lock);
        for (entry = connection->entries; entry != NULL && !holds; entry = entry->next) {
            holds = entry->provider == provider;
        }
        weivel_standard_lock_release(connection->lock);
    }
    weivel_standard_lock_release(engine->registry);
    return !holds;
}

/** 1 once every member of the group is idle and its PROVIDER_IDLE was not queued yet, which it marks queued. */
static int group_turns_idle(engine *engine, engine_provider_group *group) {
    size_t at;
    int idle;
    weivel_standard_lock_acquire(engine->counts);
    idle = !group->idle_queued;
    for (at = 0; at < group->member_count && idle; at++) {
        idle = group->members[at]->idle_queued != 0;
    }
    if (idle) {
        group->idle_queued = 1;
    }
    weivel_standard_lock_release(engine->counts);
    return idle;
}

void engine_check_idle(engine *engine, engine_provider *provider) {
    int idle;
    weivel_standard_lock_acquire(engine->counts);
    idle = provider->withdrawn && !provider->idle_queued && provider->listing == 0 && provider->in_flight == 0;
    weivel_standard_lock_release(engine->counts);
    if (!idle || !holds_nothing_of(engine, provider)) {
        return;
    }
    weivel_standard_lock_acquire(engine->counts);
    provider->idle_queued = 1;
    weivel_standard_lock_release(engine->counts);
    if (group_turns_idle(engine, provider->group)) {
        engine_record *record = provider->group->idle_record;
        provider->group->idle_record = NULL;
        engine_record_queue(engine, record);
    }
}

/** A connection that listed `index` answered its withdrawal, or ended: the provider waits on one fewer. */
void engine_listing_answered(engine *engine, engine_provider *provider) {
    weivel_standard_lock_acquire(engine->counts);
    if (provider->listing > 0) {
        provider->listing--;
    }
    weivel_standard_lock_release(engine->counts);
    engine_check_idle(engine, provider);
}

engine_outcome engine_read_withdrawn(engine_connection *connection, const uint8_t *payload, size_t length) {
    uint32_t index;
    engine_provider *provider = NULL;
    if (length != 4 || connection->export == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    index = wire_get_u32(payload);
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state != STATE_ENDED && index < connection->listed_count &&
        connection->listed_withdrawn[index] == 1) {
        connection->listed_withdrawn[index] = 2;
        provider = connection->listed[index];
    }
    weivel_standard_lock_release(connection->lock);
    if (provider == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    engine_release_attached(connection, provider->id);
    engine_listing_answered(connection->engine, provider);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * At a connection's end: every provider it listed and had withdrawn waits on it no longer. It takes no lock, since
 * nothing changes what an ended connection lists.
 */
void engine_listings_end(engine_connection *connection) {
    size_t at;
    for (at = 0; at < connection->listed_count; at++) {
        if (connection->listed_withdrawn[at] == 1) {
            connection->listed_withdrawn[at] = 2;
            engine_listing_answered(connection->engine, connection->listed[at]);
        } else {
            engine_check_idle(connection->engine, connection->listed[at]);
        }
    }
}
