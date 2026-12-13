/** First shape ends at `cancel`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Cancels. @cancels wait */
    weivel_status (*cancel)(void *context, const char *const *names, size_t name_count);
} probe_waiter;
