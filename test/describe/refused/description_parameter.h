/** First shape ends at `check`. */
typedef struct probe_checker {
    uint32_t size;
    void *context;
    weivel_status (*check)(void *context, const weivel_standard_description *description);
} probe_checker;
