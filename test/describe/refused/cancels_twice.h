/** First shape ends at `stop`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Cancels. @cancels wait */
    weivel_status (*cancel)(void *context, uint64_t ticket);
    /** Cancels again. @cancels wait */
    weivel_status (*stop)(void *context, uint64_t ticket);
} probe_waiter;
