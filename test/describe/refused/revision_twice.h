/** A definition. First shape ends at `run`. @revision 1 and @revision 2 */
typedef struct probe_runner {
    uint32_t size;
    void *context;
    weivel_status (*run)(void *context);
} probe_runner;
