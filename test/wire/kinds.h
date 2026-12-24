#ifndef WEIVEL_STANDARD_TEST_WIRE_KINDS_H
#define WEIVEL_STANDARD_TEST_WIRE_KINDS_H

/**
 * @file
 * Contracts carrying the kinds that cross as more than bytes: a definition handed in and answered, an answer holding
 * one, and a definition described beside it, described by weivel-describe into the shared test library
 * `weivel_standard_wire_probe` beside the probe.
 */

#include <stddef.h>
#include <stdint.h>

#include "export.h"
#include "weivel/description.h"
#include "weivel/services.h"

/** A definition a caller hands in, whose `wake` a caller may leave out. First shape ends at `hear`. */
typedef struct listener {
    uint32_t size;
    void *context;
    weivel_status (*hear)(void *context, uint64_t value);
    weivel_status (*wake)(void *context);
} listener;

/**
 * Takes a definition. First shape ends at `visit`.
 *
 * @revision 1
 */
typedef struct takes_definition {
    uint32_t size;
    void *context;
    /** Subscribes `heard` to `topic`. @blocking it may wait for the topic to be registered. */
    weivel_status (*subscribe)(void *context, uint64_t topic, const listener *heard);
    /** Calls `visitor` once for each value. @borrows it calls the visitor during the call only. */
    weivel_status (*visit)(void *context, uint64_t values, const listener *visitor);
} takes_definition;

/**
 * Answers a definition. First shape ends at `lend`.
 *
 * @revision 1
 */
typedef struct answers_definition {
    uint32_t size;
    void *context;
    weivel_status (*lend)(void *context, const listener **lent);
} answers_definition;

/** A struct carrying a definition. First shape ends at `lent`. */
typedef struct loan {
    uint32_t size;
    const listener *lent;
    uint64_t amount;
} loan;

/**
 * Answers a struct carrying a definition, which its release frees. First shape ends at `release_loan`.
 *
 * @revision 1
 */
typedef struct carries_definition {
    uint32_t size;
    void *context;
    weivel_status (*borrow)(void *context, uint64_t amount, loan *answer);
    void (*release_loan)(void *context, loan *answer);
} carries_definition;

/** A struct carrying a definition known only when answered, its description after it. First shape ends at
 * `served_description`. */
typedef struct offered {
    uint32_t size;
    const void *served;
    const weivel_standard_description *served_description;
} offered;

/** How rare an offer is. */
typedef enum offer_shade { OFFER_SHADE_PLAIN = 1, OFFER_SHADE_RARE = 2 } offer_shade;

/** The same, its description before it. First shape ends at `served`. */
typedef struct offered_first {
    uint32_t size;
    const weivel_standard_description *served_description;
    const void *served;
    /** How rare it is, an offer_shade. */
    uint32_t shade;
} offered_first;

/** Several offers in one answer. First shape ends at `offer_count`. */
typedef struct offer_list {
    uint32_t size;
    const offered *offers;
    size_t offer_count;
} offer_list;

/**
 * Answers a struct carrying a described definition. First shape ends at `release_offer_list`.
 *
 * @revision 1
 */
typedef struct carries_description {
    uint32_t size;
    void *context;
    weivel_status (*offer)(void *context, uint64_t amount, offered *answer);
    weivel_status (*offer_first)(void *context, uint64_t amount, offered_first *answer);
    void (*release_offered)(void *context, offered *answer);
    void (*release_offered_first)(void *context, offered_first *answer);
    weivel_status (*offer_many)(void *context, uint64_t amount, offer_list *answer);
    void (*release_offer_list)(void *context, offer_list *answer);
} carries_description;

/**
 * Takes a struct carrying a described definition, so a call into it hands the serving binding a description reference.
 * First shape ends at `accept`.
 *
 * @revision 1
 */
typedef struct takes_offer {
    uint32_t size;
    void *context;
    weivel_status (*accept)(void *context, const offered *offer);
} takes_offer;

/** A subscription a provider answers for a listener it was handed, which it may call until the handle's release. */
typedef struct subscription subscription;

/**
 * Takes a listener and answers a handle, so the listener is held until that handle is released. First shape ends at `release_subscription`.
 *
 * @revision 1
 */
typedef struct subscriptions {
    uint32_t size;
    void *context;
    /**
     * Subscribes `heard`.
     *
     * @param answered the consumer's empty handle, freed by `release_subscription`. Required.
     */
    weivel_status (*subscribe)(void *context, const listener *heard, subscription **answered);
    void (*release_subscription)(void *context, subscription *answered);
} subscriptions;

/**
 * A definition of nine operations, so what it offers spans two bytes. First shape ends at `ninth`.
 *
 * @revision 1
 */
typedef struct ninefold {
    uint32_t size;
    void *context;
    weivel_status (*first)(void *context, uint64_t value);
    weivel_status (*second)(void *context, uint64_t value);
    weivel_status (*third)(void *context, uint64_t value);
    weivel_status (*fourth)(void *context, uint64_t value);
    weivel_status (*fifth)(void *context, uint64_t value);
    weivel_status (*sixth)(void *context, uint64_t value);
    weivel_status (*seventh)(void *context, uint64_t value);
    weivel_status (*eighth)(void *context, uint64_t value);
    weivel_status (*ninth)(void *context, uint64_t value);
} ninefold;

/** What a handling is handed. First shape ends at `token`. */
typedef struct handling_request {
    uint32_t size;
    uint64_t token;
} handling_request;

/**
 * Waits and handles until cancelled, each running call cancelled by its own operation when the connection serving it
 * drops: `cancel` copies `wait`'s ticket, `cancel_handling` the token of the request `handle` points at. First shape
 * ends at `cancel_handling`.
 *
 * @revision 1
 */
typedef struct cancellable {
    uint32_t size;
    void *context;
    /** Waits until `ticket` is cancelled. @blocking until it is cancelled. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Ends the wait of `ticket`. @cancels wait as the wait's ticket names it. */
    weivel_status (*cancel)(void *context, uint64_t ticket);
    /** Handles `argument` until it is cancelled. @blocking until it is cancelled. */
    weivel_status (*handle)(void *context, const handling_request *argument);
    /** Ends the handling of `argument`. @cancels handle as the handling's token names it. */
    weivel_status (*cancel_handling)(void *context, const handling_request *argument);
} cancellable;

typedef struct cancel_receipt cancel_receipt;

/**
 * A wait whose cancel answers a handle, which a drop's cancel must release. First shape ends at `release_receipt`.
 *
 * @revision 1
 */
typedef struct receipt_cancellable {
    uint32_t size;
    void *context;
    /** Waits until `ticket` is cancelled. @blocking until it is cancelled. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /**
     * Ends the wait of `ticket`. @cancels wait and answers a receipt.
     *
     * @param receipt the consumer's empty handle, freed by `release_receipt`. Required.
     */
    weivel_status (*cancel)(void *context, uint64_t ticket, cancel_receipt **receipt);
    void (*release_receipt)(void *context, cancel_receipt *receipt);
} receipt_cancellable;


/** A listener a drop cancels: `stop` ends a `hear` of the same value. First shape ends at `stop`. */
typedef struct stoppable_listener {
    uint32_t size;
    void *context;
    weivel_status (*hear)(void *context, uint64_t value);
    /** Ends the hearing of `value`. @cancels hear */
    weivel_status (*stop)(void *context, uint64_t value);
} stoppable_listener;

/**
 * Takes a stoppable listener and answers a handle. First shape ends at `release_subscription`.
 *
 * @revision 1
 */
typedef struct stoppable_subscriptions {
    uint32_t size;
    void *context;
    /**
     * Subscribes `heard`.
     *
     * @param answered the consumer's empty handle, freed by `release_subscription`. Required.
     */
    weivel_status (*subscribe)(void *context, const stoppable_listener *heard, subscription **answered);
    void (*release_subscription)(void *context, subscription *answered);
} stoppable_subscriptions;

WIRE_PROBE_API const weivel_standard_description *wire_takes_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_answers_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_description_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_ninefold_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_subscriptions_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_takes_offer_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_cancellable_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_receipt_cancellable_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_stoppable_subscriptions_description(void);

#endif
