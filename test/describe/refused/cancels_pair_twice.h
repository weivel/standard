/** First shape ends at `cancel`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Cancels. @cancels wait ticket=ticket ticket=ticket */
    weivel_status (*cancel)(void *context, uint64_t ticket);
} probe_waiter;
