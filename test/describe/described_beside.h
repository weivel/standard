typedef struct probe_offer {
    const char *id;
    const void *definition;
    const weivel_standard_description *description;
} probe_offer;

typedef struct probe_pair {
    const void *left;
    const weivel_standard_description *left_description;
    const void *right;
    const weivel_standard_description *right_description;
} probe_pair;
