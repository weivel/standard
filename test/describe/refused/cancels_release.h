typedef struct probe_ticket probe_ticket;

/** First shape ends at `release_ticket`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. */
    weivel_status (*wait)(void *context, uint64_t ticket, probe_ticket **answered);
    /** Frees a ticket. @cancels wait */
    void (*release_ticket)(void *context, probe_ticket *answered);
} probe_waiter;
