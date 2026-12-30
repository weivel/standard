#include <stdio.h>

#include "weivel/contracts.h"
#include "weivel/description.h"
#include "weivel/event_bus.h"
#include "weivel/events.h"
#include "weivel/host.h"
#include "weivel/identity.h"
#include "weivel/json.h"
#include "weivel/layout.h"
#include "weivel/library.h"
#include "weivel/mirrors.h"
#include "weivel/scope.h"
#include "weivel/services.h"
#include "weivel/standard.h"
#include "weivel/value.h"
#include "weivel/wire.h"
#include "weivel/wire_endpoint.h"
#include "weivel/wire_driver.h"
#include "weivel/wire_pool.h"
#include "weivel/wire_pump.h"
#include "weivel/wire_engine.h"

/**
 * @file
 * Prints the layout of every public struct the standard's headers declare, as this compiler lays it out, so a language
 * that declares the same layouts by hand compares its own against the C compiler's rather than against a guess.
 *
 * Every line is plain text, fields separated by one space, numbers in decimal bytes:
 *
 *     <struct> <field> <offset> <size>
 *     <struct> sizeof <size>
 *
 * A struct's field lines come in declaration order and are followed by its sizeof line. A field of struct type is one
 * line; that struct is listed by its own name. An opaque struct has no layout and is not listed. A struct a header
 * declares only by its typedef name, as json.h does weivel_json_error, is listed by that name.
 *
 * An array field is one line carrying the array's total size and no element count, as `weivel_json_error detail`
 * does, so a consumer takes the element type and count from its own declaration. Lines end in CRLF on Windows, where
 * stdout is a text stream, and in LF elsewhere, so a consumer strips a trailing carriage return before splitting.
 */

static void print_field(const char *type, const char *field, const void *instance, const void *member,
                        size_t size) {
    printf("%s %s %zu %zu\n", type, field, (size_t)((const char *)member - (const char *)instance), size);
}

static void print_size(const char *type, size_t size) {
    printf("%s sizeof %zu\n", type, size);
}

#define FIELD(type, member)                                                                  \
    do {                                                                                     \
        static type instance;                                                                \
        print_field(#type, #member, &instance, &instance.member, sizeof instance.member);    \
    } while (0)

#define SIZE(type) print_size(#type, sizeof(type))

static void print_discovery_layouts(void) {
    FIELD(weivel_standard_identity, size);
    FIELD(weivel_standard_identity, kind);
    FIELD(weivel_standard_identity, name);
    FIELD(weivel_standard_identity, name_length);
    FIELD(weivel_standard_identity, segments);
    FIELD(weivel_standard_identity, segment_count);
    FIELD(weivel_standard_identity, commit);
    FIELD(weivel_standard_identity, commit_length);
    SIZE(weivel_standard_identity);
    FIELD(weivel_standard_discovered_plugin, manifest);
    FIELD(weivel_standard_discovered_plugin, manifest_path);
    FIELD(weivel_standard_discovered_plugin, identity_path);
    FIELD(weivel_standard_discovered_plugin, identity_id);
    FIELD(weivel_standard_discovered_plugin, repository_name);
    FIELD(weivel_standard_discovered_plugin, identity);
    FIELD(weivel_standard_discovered_plugin, entry_path);
    FIELD(weivel_standard_discovered_plugin, entry_present);
    SIZE(weivel_standard_discovered_plugin);
    FIELD(weivel_standard_discovery_failure, file);
    FIELD(weivel_standard_discovery_failure, refusal);
    SIZE(weivel_standard_discovery_failure);
    FIELD(weivel_standard_discovery, size);
    FIELD(weivel_standard_discovery, plugins);
    FIELD(weivel_standard_discovery, plugin_count);
    FIELD(weivel_standard_discovery, failures);
    FIELD(weivel_standard_discovery, failure_count);
    FIELD(weivel_standard_discovery, refusal);
    SIZE(weivel_standard_discovery);
}

static void print_library_layouts(void) {
    FIELD(weivel_standard_library_function, name);
    FIELD(weivel_standard_library_function, symbol);
    FIELD(weivel_standard_library_function, kind);
    FIELD(weivel_standard_library_function, context);
    SIZE(weivel_standard_library_function);
    FIELD(weivel_standard_library_service, id);
    FIELD(weivel_standard_library_service, functions);
    FIELD(weivel_standard_library_service, function_count);
    FIELD(weivel_standard_library_service, revision);
    FIELD(weivel_standard_library_service, host_only);
    SIZE(weivel_standard_library_service);
    FIELD(weivel_standard_library_contract, capability);
    FIELD(weivel_standard_library_contract, revision);
    SIZE(weivel_standard_library_contract);
    FIELD(weivel_standard_library_made, id);
    FIELD(weivel_standard_library_made, revision);
    SIZE(weivel_standard_library_made);
    FIELD(weivel_standard_library, size);
    FIELD(weivel_standard_library, import_name);
    FIELD(weivel_standard_library, version);
    FIELD(weivel_standard_library, release);
    FIELD(weivel_standard_library, services);
    FIELD(weivel_standard_library, service_count);
    FIELD(weivel_standard_library, storage);
    FIELD(weivel_standard_library, contracts);
    FIELD(weivel_standard_library, contract_count);
    FIELD(weivel_standard_library, described_by);
    FIELD(weivel_standard_library, made_at_run_time);
    FIELD(weivel_standard_library, made_at_run_time_count);
    SIZE(weivel_standard_library);
    FIELD(weivel_standard_contract, id);
    FIELD(weivel_standard_contract, revision);
    FIELD(weivel_standard_contract, table);
    FIELD(weivel_standard_contract, answered_by);
    FIELD(weivel_standard_contract, description);
    SIZE(weivel_standard_contract);
}

static void print_service_layouts(void) {
    FIELD(weivel_standard_mirror_list, size);
    FIELD(weivel_standard_mirror_list, templates);
    FIELD(weivel_standard_mirror_list, count);
    FIELD(weivel_standard_mirror_list, storage);
    SIZE(weivel_standard_mirror_list);
    FIELD(weivel_standard_service_refusal, size);
    FIELD(weivel_standard_service_refusal, detail);
    FIELD(weivel_standard_service_refusal, fix);
    FIELD(weivel_standard_service_refusal, storage);
    SIZE(weivel_standard_service_refusal);
    FIELD(weivel_standard_setting_value, kind);
    FIELD(weivel_standard_setting_value, boolean);
    FIELD(weivel_standard_setting_value, number);
    FIELD(weivel_standard_setting_value, text);
    FIELD(weivel_standard_setting_value, text_length);
    SIZE(weivel_standard_setting_value);
    FIELD(weivel_standard_setting, key);
    FIELD(weivel_standard_setting, value);
    SIZE(weivel_standard_setting);
    FIELD(weivel_standard_settings, size);
    FIELD(weivel_standard_settings, settings);
    FIELD(weivel_standard_settings, count);
    FIELD(weivel_standard_settings, storage);
    SIZE(weivel_standard_settings);
    FIELD(weivel_standard_setting_answer, size);
    FIELD(weivel_standard_setting_answer, value);
    FIELD(weivel_standard_setting_answer, storage);
    SIZE(weivel_standard_setting_answer);
    FIELD(weivel_standard_settings_file, size);
    FIELD(weivel_standard_settings_file, path);
    FIELD(weivel_standard_settings_file, storage);
    SIZE(weivel_standard_settings_file);
    FIELD(weivel_standard_config, size);
    FIELD(weivel_standard_config, context);
    FIELD(weivel_standard_config, all);
    FIELD(weivel_standard_config, get);
    FIELD(weivel_standard_config, set);
    FIELD(weivel_standard_config, release_settings);
    FIELD(weivel_standard_config, release_answer);
    FIELD(weivel_standard_config, release_refusal);
    FIELD(weivel_standard_config, get_tree);
    FIELD(weivel_standard_config, release_tree);
    FIELD(weivel_standard_config, settings_file);
    FIELD(weivel_standard_config, release_settings_file);
    SIZE(weivel_standard_config);
    FIELD(weivel_standard_secret, size);
    FIELD(weivel_standard_secret, bytes);
    FIELD(weivel_standard_secret, length);
    FIELD(weivel_standard_secret, storage);
    SIZE(weivel_standard_secret);
    FIELD(weivel_standard_secrets, size);
    FIELD(weivel_standard_secrets, context);
    FIELD(weivel_standard_secrets, remove);
    FIELD(weivel_standard_secrets, get);
    FIELD(weivel_standard_secrets, set);
    FIELD(weivel_standard_secrets, release_secret);
    FIELD(weivel_standard_secrets, release_refusal);
    SIZE(weivel_standard_secrets);
    FIELD(weivel_standard_paths, size);
    FIELD(weivel_standard_paths, context);
    FIELD(weivel_standard_paths, cache);
    FIELD(weivel_standard_paths, config);
    FIELD(weivel_standard_paths, plugin);
    SIZE(weivel_standard_paths);
    FIELD(weivel_standard_log, size);
    FIELD(weivel_standard_log, context);
    FIELD(weivel_standard_log, write);
    FIELD(weivel_standard_log, release_refusal);
    SIZE(weivel_standard_log);
    FIELD(weivel_standard_scope_service, id);
    FIELD(weivel_standard_scope_service, definition);
    FIELD(weivel_standard_scope_service, description);
    SIZE(weivel_standard_scope_service);
    FIELD(weivel_standard_scope, size);
    FIELD(weivel_standard_scope, config);
    FIELD(weivel_standard_scope, secrets);
    FIELD(weivel_standard_scope, paths);
    FIELD(weivel_standard_scope, log);
    FIELD(weivel_standard_scope, storage);
    FIELD(weivel_standard_scope, services);
    FIELD(weivel_standard_scope, service_count);
    SIZE(weivel_standard_scope);
    FIELD(weivel_standard_scopes, size);
    FIELD(weivel_standard_scopes, context);
    FIELD(weivel_standard_scopes, open);
    FIELD(weivel_standard_scopes, release_scope);
    FIELD(weivel_standard_scopes, release_refusal);
    SIZE(weivel_standard_scopes);
}

static void print_host_layouts(void) {
    FIELD(weivel_standard_host_library, binary);
    FIELD(weivel_standard_host_library, declaration);
    SIZE(weivel_standard_host_library);
    FIELD(weivel_standard_host_plugin, directory);
    FIELD(weivel_standard_host_plugin, manifest);
    FIELD(weivel_standard_host_plugin, entry);
    SIZE(weivel_standard_host_plugin);
    FIELD(weivel_standard_host_export, capabilities);
    FIELD(weivel_standard_host_export, capability_count);
    FIELD(weivel_standard_host_export, endpoint);
    FIELD(weivel_standard_host_export, secret);
    FIELD(weivel_standard_host_export, secret_length);
    SIZE(weivel_standard_host_export);
    FIELD(weivel_standard_host_import, endpoint);
    FIELD(weivel_standard_host_import, secret);
    FIELD(weivel_standard_host_import, secret_length);
    SIZE(weivel_standard_host_import);
    FIELD(weivel_standard_host_plan, size);
    FIELD(weivel_standard_host_plan, mode);
    FIELD(weivel_standard_host_plan, libraries);
    FIELD(weivel_standard_host_plan, library_count);
    FIELD(weivel_standard_host_plan, plugins);
    FIELD(weivel_standard_host_plan, plugin_count);
    FIELD(weivel_standard_host_plan, action_plugin);
    FIELD(weivel_standard_host_plan, action_name);
    FIELD(weivel_standard_host_plan, action_arguments);
    FIELD(weivel_standard_host_plan, storage);
    FIELD(weivel_standard_host_plan, action_service);
    FIELD(weivel_standard_host_plan, action_method);
    FIELD(weivel_standard_host_plan, event_queue_capacity);
    FIELD(weivel_standard_host_plan, exports);
    FIELD(weivel_standard_host_plan, export_count);
    FIELD(weivel_standard_host_plan, imports);
    FIELD(weivel_standard_host_plan, import_count);
    SIZE(weivel_standard_host_plan);
    FIELD(weivel_standard_host_outcome, manifest);
    FIELD(weivel_standard_host_outcome, state);
    FIELD(weivel_standard_host_outcome, detail);
    SIZE(weivel_standard_host_outcome);
    FIELD(weivel_standard_host_join, id);
    FIELD(weivel_standard_host_join, endpoint);
    FIELD(weivel_standard_host_join, secret);
    FIELD(weivel_standard_host_join, secret_length);
    SIZE(weivel_standard_host_join);
    FIELD(weivel_standard_host_joined, size);
    FIELD(weivel_standard_host_joined, state);
    FIELD(weivel_standard_host_joined, id);
    FIELD(weivel_standard_host_joined, why);
    FIELD(weivel_standard_host_joined, was_listed);
    FIELD(weivel_standard_host_joined, detail);
    FIELD(weivel_standard_host_joined, capabilities);
    FIELD(weivel_standard_host_joined, capability_count);
    SIZE(weivel_standard_host_joined);
    FIELD(weivel_standard_host_next, size);
    FIELD(weivel_standard_host_next, has_next);
    FIELD(weivel_standard_host_next, next);
    FIELD(weivel_standard_host_next, storage);
    FIELD(weivel_standard_host_next, joins);
    FIELD(weivel_standard_host_next, join_count);
    SIZE(weivel_standard_host_next);
    FIELD(weivel_standard_host, size);
    FIELD(weivel_standard_host, context);
    FIELD(weivel_standard_host, start);
    FIELD(weivel_standard_host, started);
    FIELD(weivel_standard_host, tick);
    FIELD(weivel_standard_host, finished);
    FIELD(weivel_standard_host, stop);
    FIELD(weivel_standard_host, release_plan);
    FIELD(weivel_standard_host, release_next);
    FIELD(weivel_standard_host, release_refusal);
    FIELD(weivel_standard_host, joined);
    SIZE(weivel_standard_host);
    FIELD(weivel_standard_event, size);
    FIELD(weivel_standard_event, topic);
    FIELD(weivel_standard_event, publisher);
    FIELD(weivel_standard_event, payload);
    FIELD(weivel_standard_event, dropped);
    SIZE(weivel_standard_event);
    FIELD(weivel_standard_event_listener, size);
    FIELD(weivel_standard_event_listener, context);
    FIELD(weivel_standard_event_listener, hear);
    SIZE(weivel_standard_event_listener);
    FIELD(weivel_standard_events, size);
    FIELD(weivel_standard_events, context);
    FIELD(weivel_standard_events, publish);
    FIELD(weivel_standard_events, subscribe);
    FIELD(weivel_standard_events, release_subscription);
    FIELD(weivel_standard_events, release_refusal);
    SIZE(weivel_standard_events);
    FIELD(weivel_standard_event_bus_options, size);
    FIELD(weivel_standard_event_bus_options, queue_capacity);
    FIELD(weivel_standard_event_bus_options, wake);
    FIELD(weivel_standard_event_bus_options, wake_context);
    SIZE(weivel_standard_event_bus_options);
}

static void print_wire_layouts(void) {
    FIELD(weivel_standard_wire_header, size);
    FIELD(weivel_standard_wire_header, kind);
    FIELD(weivel_standard_wire_header, call);
    FIELD(weivel_standard_wire_header, operation);
    FIELD(weivel_standard_wire_header, status);
    SIZE(weivel_standard_wire_header);
    FIELD(weivel_standard_wire_buffer, size);
    FIELD(weivel_standard_wire_buffer, bytes);
    FIELD(weivel_standard_wire_buffer, length);
    FIELD(weivel_standard_wire_buffer, capacity);
    SIZE(weivel_standard_wire_buffer);
    FIELD(weivel_standard_wire_limits, size);
    FIELD(weivel_standard_wire_limits, frame_bytes);
    FIELD(weivel_standard_wire_limits, nodes);
    FIELD(weivel_standard_wire_limits, memory_bytes);
    FIELD(weivel_standard_wire_limits, depth);
    SIZE(weivel_standard_wire_limits);
    FIELD(weivel_standard_wire_handles, size);
    FIELD(weivel_standard_wire_handles, context);
    FIELD(weivel_standard_wire_handles, identify);
    FIELD(weivel_standard_wire_handles, find);
    FIELD(weivel_standard_wire_handles, name_definition);
    FIELD(weivel_standard_wire_handles, find_definition);
    FIELD(weivel_standard_wire_handles, hold_answer);
    FIELD(weivel_standard_wire_handles, held_answer);
    SIZE(weivel_standard_wire_handles);
    FIELD(weivel_standard_wire_staged_references, size);
    FIELD(weivel_standard_wire_staged_references, context);
    FIELD(weivel_standard_wire_staged_references, handles);
    FIELD(weivel_standard_wire_staged_references, identify_description);
    FIELD(weivel_standard_wire_staged_references, find_description);
    SIZE(weivel_standard_wire_staged_references);
    FIELD(weivel_standard_wire_session, size);
    FIELD(weivel_standard_wire_session, secret);
    FIELD(weivel_standard_wire_session, secret_length);
    FIELD(weivel_standard_wire_session, fingerprint);
    FIELD(weivel_standard_wire_session, deadline_milliseconds);
    SIZE(weivel_standard_wire_session);
    FIELD(weivel_standard_wire_engine_area, size);
    FIELD(weivel_standard_wire_engine_area, in);
    FIELD(weivel_standard_wire_engine_area, in_capacity);
    FIELD(weivel_standard_wire_engine_area, out);
    FIELD(weivel_standard_wire_engine_area, out_capacity);
    FIELD(weivel_standard_wire_engine_area, out_length);
    FIELD(weivel_standard_wire_engine_area, in_length);
    SIZE(weivel_standard_wire_engine_area);
    FIELD(weivel_standard_wire_engine_bounds, size);
    FIELD(weivel_standard_wire_engine_bounds, entries);
    FIELD(weivel_standard_wire_engine_bounds, stand_ins);
    FIELD(weivel_standard_wire_engine_bounds, kept_answers);
    FIELD(weivel_standard_wire_engine_bounds, descriptions);
    FIELD(weivel_standard_wire_engine_bounds, blocking_per_connection);
    FIELD(weivel_standard_wire_engine_bounds, blocking_per_export);
    FIELD(weivel_standard_wire_engine_bounds, nonblocking_per_connection);
    FIELD(weivel_standard_wire_engine_bounds, nonblocking_per_export);
    FIELD(weivel_standard_wire_engine_bounds, feed_frames_high);
    FIELD(weivel_standard_wire_engine_bounds, feed_frames_bound);
    FIELD(weivel_standard_wire_engine_bounds, records_high);
    FIELD(weivel_standard_wire_engine_bounds, records_bound);
    FIELD(weivel_standard_wire_engine_bounds, kept_stand_ins);
    FIELD(weivel_standard_wire_engine_bounds, kept_answer_bytes);
    FIELD(weivel_standard_wire_engine_bounds, frames_high);
    FIELD(weivel_standard_wire_engine_bounds, frames_bound);
    FIELD(weivel_standard_wire_engine_bounds, program_descriptions);
    SIZE(weivel_standard_wire_engine_bounds);
    FIELD(weivel_standard_wire_engine_options, size);
    FIELD(weivel_standard_wire_engine_options, version);
    FIELD(weivel_standard_wire_engine_options, limits);
    FIELD(weivel_standard_wire_engine_options, bounds);
    FIELD(weivel_standard_wire_engine_options, wake);
    FIELD(weivel_standard_wire_engine_options, wake_context);
    FIELD(weivel_standard_wire_engine_options, submit);
    FIELD(weivel_standard_wire_engine_options, submit_context);
    FIELD(weivel_standard_wire_engine_options, seed);
    FIELD(weivel_standard_wire_engine_options, withdrawal_milliseconds);
    FIELD(weivel_standard_wire_engine_options, waits);
    FIELD(weivel_standard_wire_engine_options, waits_context);
    SIZE(weivel_standard_wire_engine_options);
    FIELD(weivel_standard_wire_engine_opening, size);
    FIELD(weivel_standard_wire_engine_opening, role);
    FIELD(weivel_standard_wire_engine_opening, export_id);
    FIELD(weivel_standard_wire_engine_opening, secret);
    FIELD(weivel_standard_wire_engine_opening, secret_length);
    FIELD(weivel_standard_wire_engine_opening, nonce);
    FIELD(weivel_standard_wire_engine_opening, deadline_milliseconds);
    FIELD(weivel_standard_wire_engine_opening, now);
    FIELD(weivel_standard_wire_engine_opening, try_write);
    FIELD(weivel_standard_wire_engine_opening, try_write_context);
    FIELD(weivel_standard_wire_engine_opening, signal);
    SIZE(weivel_standard_wire_engine_opening);
    FIELD(weivel_standard_wire_engine_provider, size);
    FIELD(weivel_standard_wire_engine_provider, capability);
    FIELD(weivel_standard_wire_engine_provider, import_name);
    FIELD(weivel_standard_wire_engine_provider, identity);
    FIELD(weivel_standard_wire_engine_provider, serving);
    FIELD(weivel_standard_wire_engine_provider, definition);
    FIELD(weivel_standard_wire_engine_provider, token);
    FIELD(weivel_standard_wire_engine_provider, capabilities);
    FIELD(weivel_standard_wire_engine_provider, definitions);
    FIELD(weivel_standard_wire_engine_provider, capability_count);
    SIZE(weivel_standard_wire_engine_provider);
    FIELD(weivel_standard_wire_engine_adoption, size);
    FIELD(weivel_standard_wire_engine_adoption, kind);
    FIELD(weivel_standard_wire_engine_adoption, token);
    FIELD(weivel_standard_wire_engine_adoption, description);
    FIELD(weivel_standard_wire_engine_adoption, offered);
    FIELD(weivel_standard_wire_engine_adoption, offered_length);
    FIELD(weivel_standard_wire_engine_adoption, handle_type);
    SIZE(weivel_standard_wire_engine_adoption);
    FIELD(weivel_standard_wire_engine_functions, size);
    FIELD(weivel_standard_wire_engine_functions, version);
    FIELD(weivel_standard_wire_engine_functions, create);
    FIELD(weivel_standard_wire_engine_functions, destroy);
    FIELD(weivel_standard_wire_engine_functions, advance);
    FIELD(weivel_standard_wire_engine_functions, next_deadline);
    FIELD(weivel_standard_wire_engine_functions, mark_thread);
    FIELD(weivel_standard_wire_engine_functions, records);
    FIELD(weivel_standard_wire_engine_functions, contract);
    FIELD(weivel_standard_wire_engine_functions, export_capabilities);
    FIELD(weivel_standard_wire_engine_functions, provide);
    FIELD(weivel_standard_wire_engine_functions, withdraw);
    FIELD(weivel_standard_wire_engine_functions, open);
    FIELD(weivel_standard_wire_engine_functions, feed);
    FIELD(weivel_standard_wire_engine_functions, take);
    FIELD(weivel_standard_wire_engine_functions, writable);
    FIELD(weivel_standard_wire_engine_functions, end);
    FIELD(weivel_standard_wire_engine_functions, adopt);
    FIELD(weivel_standard_wire_engine_functions, call);
    FIELD(weivel_standard_wire_engine_functions, invoke);
    FIELD(weivel_standard_wire_engine_functions, answer);
    FIELD(weivel_standard_wire_engine_functions, release);
    FIELD(weivel_standard_wire_engine_functions, description);
    FIELD(weivel_standard_wire_engine_functions, stand_in);
    FIELD(weivel_standard_wire_engine_functions, is_stand_in);
    FIELD(weivel_standard_wire_engine_functions, run);
    FIELD(weivel_standard_wire_engine_functions, mirrored);
    FIELD(weivel_standard_wire_engine_functions, forget);
    FIELD(weivel_standard_wire_engine_functions, enter_serve);
    FIELD(weivel_standard_wire_engine_functions, leave_serve);
    SIZE(weivel_standard_wire_engine_functions);
    FIELD(weivel_standard_wire_driver_callbacks, size);
    FIELD(weivel_standard_wire_driver_callbacks, context);
    FIELD(weivel_standard_wire_driver_callbacks, mirror);
    FIELD(weivel_standard_wire_driver_callbacks, withdrawn);
    FIELD(weivel_standard_wire_driver_callbacks, provider_idle);
    FIELD(weivel_standard_wire_driver_callbacks, ended);
    FIELD(weivel_standard_wire_driver_callbacks, log);
    FIELD(weivel_standard_wire_driver_callbacks, listed);
    FIELD(weivel_standard_wire_driver_callbacks, connected);
    FIELD(weivel_standard_wire_driver_callbacks, serve);
    FIELD(weivel_standard_wire_driver_callbacks, release);
    FIELD(weivel_standard_wire_driver_callbacks, let_go);
    FIELD(weivel_standard_wire_driver_callbacks, cancels_ran);
    SIZE(weivel_standard_wire_driver_callbacks);
    FIELD(weivel_standard_wire_driver_capability, entry);
    FIELD(weivel_standard_wire_driver_capability, capability);
    SIZE(weivel_standard_wire_driver_capability);
    FIELD(weivel_standard_wire_driver_options, size);
    FIELD(weivel_standard_wire_driver_options, callbacks);
    FIELD(weivel_standard_wire_driver_options, limits);
    FIELD(weivel_standard_wire_driver_options, bounds);
    FIELD(weivel_standard_wire_driver_options, withdrawal_milliseconds);
    FIELD(weivel_standard_wire_driver_options, thread_ceiling);
    SIZE(weivel_standard_wire_driver_options);
    FIELD(weivel_standard_wire_pool_job, run);
    FIELD(weivel_standard_wire_pool_job, next);
    SIZE(weivel_standard_wire_pool_job);
    FIELD(weivel_standard_wire_pool_options, size);
    FIELD(weivel_standard_wire_pool_options, thread_ceiling);
    SIZE(weivel_standard_wire_pool_options);
    FIELD(weivel_standard_wire_pool_functions, size);
    FIELD(weivel_standard_wire_pool_functions, create);
    FIELD(weivel_standard_wire_pool_functions, submit);
    FIELD(weivel_standard_wire_pool_functions, stop);
    FIELD(weivel_standard_wire_pool_functions, destroy);
    SIZE(weivel_standard_wire_pool_functions);
    FIELD(weivel_standard_wire_pump_options, size);
    FIELD(weivel_standard_wire_pump_options, limits);
    FIELD(weivel_standard_wire_pump_options, bounds);
    FIELD(weivel_standard_wire_pump_options, withdrawal_milliseconds);
    FIELD(weivel_standard_wire_pump_options, wake);
    FIELD(weivel_standard_wire_pump_options, wake_context);
    FIELD(weivel_standard_wire_pump_options, submit);
    FIELD(weivel_standard_wire_pump_options, submit_context);
    SIZE(weivel_standard_wire_pump_options);
    FIELD(weivel_standard_wire_pump_functions, size);
    FIELD(weivel_standard_wire_pump_functions, create);
    FIELD(weivel_standard_wire_pump_functions, engine);
    FIELD(weivel_standard_wire_pump_functions, listen);
    FIELD(weivel_standard_wire_pump_functions, connect);
    FIELD(weivel_standard_wire_pump_functions, end);
    FIELD(weivel_standard_wire_pump_functions, accepted);
    FIELD(weivel_standard_wire_pump_functions, connected);
    FIELD(weivel_standard_wire_pump_functions, ended);
    FIELD(weivel_standard_wire_pump_functions, stop);
    FIELD(weivel_standard_wire_pump_functions, destroy);
    FIELD(weivel_standard_wire_pump_functions, stop_connecting);
    SIZE(weivel_standard_wire_pump_functions);
}

static void print_validation_layouts(void) {
    FIELD(weivel_standard_refusal, size);
    FIELD(weivel_standard_refusal, code);
    FIELD(weivel_standard_refusal, detail);
    FIELD(weivel_standard_refusal, fix);
    FIELD(weivel_standard_refusal, path);
    FIELD(weivel_standard_refusal, storage);
    SIZE(weivel_standard_refusal);
    FIELD(weivel_standard_validation_options, size);
    FIELD(weivel_standard_validation_options, well_known_services);
    SIZE(weivel_standard_validation_options);
    FIELD(weivel_standard_validation, size);
    FIELD(weivel_standard_validation, valid);
    FIELD(weivel_standard_validation, paths);
    FIELD(weivel_standard_validation, refusal);
    FIELD(weivel_standard_validation, storage);
    SIZE(weivel_standard_validation);
}

static void print_description_layouts(void) {
    FIELD(weivel_standard_described_member, name);
    FIELD(weivel_standard_described_member, offset);
    FIELD(weivel_standard_described_member, size);
    FIELD(weivel_standard_described_member, kind);
    FIELD(weivel_standard_described_member, element);
    FIELD(weivel_standard_described_member, type);
    FIELD(weivel_standard_described_member, count);
    FIELD(weivel_standard_described_member, release);
    SIZE(weivel_standard_described_member);
    FIELD(weivel_standard_described_type, name);
    FIELD(weivel_standard_described_type, size);
    FIELD(weivel_standard_described_type, first_shape);
    FIELD(weivel_standard_described_type, members);
    FIELD(weivel_standard_described_type, member_count);
    SIZE(weivel_standard_described_type);
    FIELD(weivel_standard_described_enum_entry, name);
    FIELD(weivel_standard_described_enum_entry, number);
    SIZE(weivel_standard_described_enum_entry);
    FIELD(weivel_standard_described_enum, name);
    FIELD(weivel_standard_described_enum, entries);
    FIELD(weivel_standard_described_enum, entry_count);
    SIZE(weivel_standard_described_enum);
    FIELD(weivel_standard_described_parameter, name);
    FIELD(weivel_standard_described_parameter, kind);
    FIELD(weivel_standard_described_parameter, role);
    FIELD(weivel_standard_described_parameter, element);
    FIELD(weivel_standard_described_parameter, type);
    FIELD(weivel_standard_described_parameter, count);
    FIELD(weivel_standard_described_parameter, release);
    SIZE(weivel_standard_described_parameter);
    FIELD(weivel_standard_described_operation, name);
    FIELD(weivel_standard_described_operation, offset);
    FIELD(weivel_standard_described_operation, returns);
    FIELD(weivel_standard_described_operation, parameters);
    FIELD(weivel_standard_described_operation, parameter_count);
    SIZE(weivel_standard_described_operation);
    FIELD(weivel_standard_described_copy, to);
    FIELD(weivel_standard_described_copy, from);
    SIZE(weivel_standard_described_copy);
    FIELD(weivel_standard_described_cancel, operation);
    FIELD(weivel_standard_described_cancel, cancelled);
    FIELD(weivel_standard_described_cancel, copies);
    FIELD(weivel_standard_described_cancel, copy_count);
    SIZE(weivel_standard_described_cancel);
    FIELD(weivel_standard_description, size);
    FIELD(weivel_standard_description, definition);
    FIELD(weivel_standard_description, types);
    FIELD(weivel_standard_description, type_count);
    FIELD(weivel_standard_description, enums);
    FIELD(weivel_standard_description, enum_count);
    FIELD(weivel_standard_description, operations);
    FIELD(weivel_standard_description, operation_count);
    FIELD(weivel_standard_description, blocking);
    FIELD(weivel_standard_description, blocking_count);
    FIELD(weivel_standard_description, definitions);
    FIELD(weivel_standard_description, definition_count);
    FIELD(weivel_standard_description, borrowing);
    FIELD(weivel_standard_description, borrowing_count);
    FIELD(weivel_standard_description, cancels);
    FIELD(weivel_standard_description, cancel_count);
    FIELD(weivel_standard_description, revision);
    SIZE(weivel_standard_description);
}

static void print_value_layouts(void) {
    FIELD(weivel_standard_value, kind);
    FIELD(weivel_standard_value, boolean);
    FIELD(weivel_standard_value, number);
    FIELD(weivel_standard_value, text);
    FIELD(weivel_standard_value, length);
    FIELD(weivel_standard_value, items);
    FIELD(weivel_standard_value, entries);
    FIELD(weivel_standard_value, count);
    SIZE(weivel_standard_value);
    FIELD(weivel_standard_entry, key);
    FIELD(weivel_standard_entry, key_length);
    FIELD(weivel_standard_entry, value);
    SIZE(weivel_standard_entry);
    FIELD(weivel_standard_value_tree, size);
    FIELD(weivel_standard_value_tree, root);
    FIELD(weivel_standard_value_tree, storage);
    SIZE(weivel_standard_value_tree);
}

static void print_json_layouts(void) {
    FIELD(weivel_json_error, size);
    FIELD(weivel_json_error, line);
    FIELD(weivel_json_error, column);
    FIELD(weivel_json_error, message);
    FIELD(weivel_json_error, detail);
    FIELD(weivel_json_error, out_of_memory);
    SIZE(weivel_json_error);
}

int main(void) {
    print_json_layouts();
    print_discovery_layouts();
    print_library_layouts();
    print_description_layouts();
    print_value_layouts();
    print_service_layouts();
    print_host_layouts();
    print_wire_layouts();
    print_validation_layouts();
    return fflush(stdout) == 0 ? 0 : 1;
}
