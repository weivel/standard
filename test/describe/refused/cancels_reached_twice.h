/** A note. First shape ends at `token`. */
typedef struct probe_note {
    uint32_t size;
    uint64_t token;
} probe_note;
/** A pair of notes. First shape ends at `second`. */
typedef struct probe_pair {
    uint32_t size;
    const probe_note *first;
    const probe_note *second;
} probe_pair;
/** First shape ends at `cancel`. */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits. */
    weivel_status (*wait)(void *context, const probe_pair *pair);
    /** Cancels. @cancels wait */
    weivel_status (*cancel)(void *context, const probe_pair *pair);
} probe_waiter;
