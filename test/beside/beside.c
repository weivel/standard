/**
 * The project's own header and the one made of its contracts in one file, compiled as C and, through a file of the build
 * that includes this one, as C++: the functions below are of the project's types and stand in the made table without a
 * cast.
 */
#include "orchard.h"
#include "orchard_contracts.h"

#include "check.h"

static orchard_status climb(void *context, const orchard_spot *spot, orchard_ladder **ladder,
                            orchard_refusal *refusal) {
    (void)context;
    (void)refusal;
    *ladder = NULL;
    return spot->tree == 0 ? ORCHARD_NONE : ORCHARD_OK;
}

static orchard_status pick(void *context, orchard_ladder *ladder, orchard_basket *basket, orchard_refusal *refusal) {
    (void)context;
    (void)ladder;
    basket->fruits = NULL;
    basket->fruit_count = 0;
    refusal->detail = "nothing is ripe";
    return ORCHARD_REFUSED;
}

static orchard_status listen(void *context, const orchard_ear *ear) {
    (void)context;
    return ear->hear(ear->context, "ripe");
}

static orchard_status hear(void *context, const char *text) {
    *(const char **)context = text;
    return ORCHARD_OK;
}

static void leave(void *context, orchard_ladder *ladder) {
    (void)context;
    (void)ladder;
}

static void release_basket(void *context, orchard_basket *basket) {
    (void)context;
    basket->storage = NULL;
}

static void release_refusal(void *context, orchard_refusal *refusal) {
    (void)context;
    refusal->detail = NULL;
}

int main(void) {
    static const orchard_picking TABLE = {(uint32_t)sizeof(orchard_picking), NULL, climb, pick, listen, leave,
                                          release_basket, release_refusal};
    const orchard_spot spot = {1, 2};
    orchard_ladder *ladder = NULL;
    orchard_basket basket = {(uint32_t)sizeof(orchard_basket), NULL, 0, NULL};
    orchard_refusal refusal = {(uint32_t)sizeof(orchard_refusal), NULL, NULL, NULL};
    const char *heard = NULL;
    const orchard_ear ear = {(uint32_t)sizeof(orchard_ear), &heard, hear};
    CHECK(TABLE.listen(TABLE.context, &ear) == ORCHARD_OK);
    check_text(heard, "ripe", "what the project's listener heard");
    CHECK(TABLE.climb(TABLE.context, &spot, &ladder, &refusal) == ORCHARD_OK);
    CHECK(TABLE.pick(TABLE.context, ladder, &basket, &refusal) == ORCHARD_REFUSED);
    check_text(refusal.detail, "nothing is ripe", "the project's refusal");
    TABLE.release_refusal(TABLE.context, &refusal);
    TABLE.release_basket(TABLE.context, &basket);
    TABLE.leave(TABLE.context, ladder);
    return check_summary("header_beside_test");
}
