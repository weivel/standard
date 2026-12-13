/** First shape ends at `cancel`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. @blocking until called. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Cancels. @blocking for no reason. @cancels wait */
    weivel_status (*cancel)(void *context, uint64_t ticket);
} probe_waiter;
