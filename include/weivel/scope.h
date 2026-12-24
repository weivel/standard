#ifndef WEIVEL_STANDARD_SCOPE_H
#define WEIVEL_STANDARD_SCOPE_H

/**
 * @file
 * The scope service: its id, and its definition, through which a host answers each plugin the standard services as
 * that plugin alone sees them. It follows every convention of `weivel/services.h`.
 *
 * Scope. Each definition a scope answers is the plugin's own, made for that plugin and handed to no other, so the
 * services' rule that no operation names a plugin holds: the plugin is chosen once, when the scope is opened, and
 * never again in a call.
 */

#include <stdint.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/services.h"
#include "weivel/standard_api.h"

/** The service id of the scopes a host opens for its plugins. */
#define WEIVEL_STANDARD_SERVICE_SCOPE "weivel.scope"

/** The same id as a function, for a binding that cannot read a macro; it answers a static NUL-terminated string. */
WEIVEL_STANDARD_API const char *weivel_standard_service_scope(void);

/**
 * A further service a scope answers its plugin, under an id the provider names: a `definition` made for that plugin
 * alone, of a struct the standard does not know, and the `description` describing it, without which no language but
 * the provider's could bind it.
 */
typedef struct weivel_standard_scope_service {
    const char *id;
    const void *definition;
    const weivel_standard_description *description;
} weivel_standard_scope_service;

/**
 * One plugin's own services, as scopes' `open` answers them: each definition is the plugin's alone, or NULL where the
 * provider offers that plugin none, and each is valid until the scope is released. First shape ends at `storage`.
 *
 * `services` lists the further services the provider answers that plugin beside the four, appended after the first
 * shape: the provider writes the list only within the `size` the consumer handed in (WEIVEL_STANDARD_HOLDS on
 * `service_count`), and a program built against the standard's version 2 or later reads it. The list, its ids and its
 * descriptions live until the scope is released, and each further service is held to the Threads rule of
 * `weivel/services.h` as every definition is. A host program offers each to that plugin alone under its `id`, once
 * weivel_standard_description_check passed its `description` (its `answered_by` is not read), and refuses the plugin,
 * withdrawing every offer already made, when an id is NULL, empty, one of the standard's own services, given twice,
 * declared by a loaded library or registered by another plugin when the scope opens; when a definition is NULL; when a
 * service has no description or the check refuses it; and when `services` is NULL beside a `service_count` above zero.
 * The first claim holds: an id is judged against what is registered when the scope opens, so a plugin later in
 * the plan that registers an id a scope already offered fails its own activation.
 */
typedef struct weivel_standard_scope {
    uint32_t size;
    const weivel_standard_config *config;
    const weivel_standard_secrets *secrets;
    const weivel_standard_paths *paths;
    const weivel_standard_log *log;
    void *storage;
    const weivel_standard_scope_service *services;
    size_t service_count;
} weivel_standard_scope;

/**
 * The scopes a host opens, served under WEIVEL_STANDARD_SERVICE_SCOPE. A host program opens a plugin's scope
 * immediately before that plugin's activation, in the plan's order (`weivel/host.h`). First shape ends at
 * `release_refusal`.
 *
 * @revision 1
 */
typedef struct weivel_standard_scopes {
    uint32_t size;
    void *context;
    /**
     * Opens the scope of one plugin.
     *
     * @param manifest_path the path of the plugin's manifest, NUL-terminated UTF-8, naming the plugin. Required.
     * @param scope the consumer's empty answer. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     * @return OK with the plugin's own definitions; REFUSED when the provider declines that plugin, as when the
     * settings it declares are wrong.
     */
    weivel_status (*open)(void *context, const char *manifest_path, weivel_standard_scope *scope,
                          weivel_standard_service_refusal *refusal);
    void (*release_scope)(void *context, weivel_standard_scope *scope);
    void (*release_refusal)(void *context, weivel_standard_service_refusal *refusal);
} weivel_standard_scopes;

#endif
