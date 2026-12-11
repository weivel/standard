/** First shape ends at `run`. */
typedef struct probe_service {
    uint32_t size;
    void *context;
    /** Runs once. @borrows it is handed nothing to lend. */
    weivel_status (*run)(void *context, uint64_t times);
} probe_service;
