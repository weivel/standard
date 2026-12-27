#include "test_threads.h"

#include "check.h"
#include "reels/reels.h"

#include <string.h>

/**
 * @file
 * The reels library itself: it counts a release under a call, a call that meets a released reel and a reel outliving
 * its loan, so a language that breaks the promise is told so, and counts none of them when it is kept.
 */

typedef struct playing_call {
    reel *playing;
    int splices;
    uint64_t frame;
    weivel_status status;
} playing_call;

static const reel_player *player(void) {
    return reel_player_definition();
}

static reel_counts counted(void) {
    reel_counts counts;
    memset(&counts, 0, sizeof counts);
    reels_count(&counts);
    return counts;
}

static void play(void *argument) {
    playing_call *call = argument;
    reel_clip clip;
    memset(&clip, 0, sizeof clip);
    clip.size = (uint32_t)sizeof clip;
    clip.reel = call->playing;
    clip.skip = 2;
    call->status = call->splices ? player()->splice(player()->context, &clip, &call->frame)
                                 : player()->next(player()->context, call->playing, &call->frame);
}

static int await_entered(uint32_t calls) {
    unsigned long long until = milliseconds_now() + 10000;
    while (counted().entered < calls) {
        if (milliseconds_now() > until) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static reel *loaded_at(uint64_t start) {
    reel *loaded = NULL;
    CHECK(player()->load(player()->context, start, &loaded) == WEIVEL_STATUS_OK && loaded != NULL);
    return loaded;
}

/** One call held at the gate, its reel released before the gate opens or after the call returned. */
static reel_counts released_around_a_call(int splices, int while_inside) {
    playing_call call;
    started_thread thread;
    memset(&call, 0, sizeof call);
    reels_begin(1);
    call.playing = loaded_at(4);
    call.splices = splices;
    CHECK(thread_start(&thread, play, &call));
    CHECK(await_entered(1));
    if (while_inside) {
        player()->release_reel(player()->context, call.playing);
    }
    reels_open_gate();
    thread_join(&thread);
    CHECK(call.status == WEIVEL_STATUS_OK && call.frame == (splices ? 7u : 5u));
    if (!while_inside) {
        player()->release_reel(player()->context, call.playing);
    }
    return counted();
}

static void a_release_after_the_call_is_no_fault(void) {
    int splices;
    for (splices = 0; splices < 2; splices++) {
        reel_counts counts = released_around_a_call(splices, 0);
        CHECK(counts.entered == 1 && counts.released == 1);
        CHECK(counts.released_under_call == 0 && counts.met_released == 0);
    }
}

static void a_release_under_the_call_is_counted(void) {
    int splices;
    for (splices = 0; splices < 2; splices++) {
        reel_counts counts = released_around_a_call(splices, 1);
        CHECK(counts.entered == 1 && counts.released == 1);
        CHECK(counts.released_under_call == 1 && counts.met_released == 1);
    }
}

static void a_call_with_a_released_reel_is_counted(void) {
    uint64_t frame = 0;
    reel *playing;
    reels_begin(0);
    playing = loaded_at(0);
    player()->release_reel(player()->context, playing);
    CHECK(player()->next(player()->context, playing, &frame) == WEIVEL_STATUS_OK);
    CHECK(counted().released_under_call == 0 && counted().met_released == 1);
}

static void a_reel_outliving_its_loan_is_counted(void) {
    int loan_first;
    for (loan_first = 0; loan_first < 2; loan_first++) {
        reel_loan loan;
        reel *loaded = NULL;
        memset(&loan, 0, sizeof loan);
        loan.size = (uint32_t)sizeof loan;
        reels_begin(0);
        CHECK(player()->lend(player()->context, &loan) == WEIVEL_STATUS_OK && loan.booth != NULL);
        CHECK(loan.booth->load(loan.booth->context, 1, &loaded) == WEIVEL_STATUS_OK);
        if (loan_first) {
            player()->release_loan(player()->context, &loan);
        }
        loan.booth->release_reel(loan.booth->context, loaded);
        if (!loan_first) {
            player()->release_loan(player()->context, &loan);
        }
        CHECK(counted().loans_released == 1 && counted().released == 1);
        CHECK(counted().released_after_loan == (uint32_t)loan_first);
    }
}

static void more_reels_than_it_holds_are_out_of_memory(void) {
    reel *loaded = NULL;
    int at;
    reels_begin(0);
    for (at = 0; at < REELS_CAPACITY; at++) {
        loaded_at(0);
    }
    CHECK(player()->load(player()->context, 0, &loaded) == WEIVEL_STATUS_OUT_OF_MEMORY && loaded == NULL);
}

int main(void) {
    a_release_after_the_call_is_no_fault();
    a_release_under_the_call_is_counted();
    a_call_with_a_released_reel_is_counted();
    a_reel_outliving_its_loan_is_counted();
    more_reels_than_it_holds_are_out_of_memory();
    return check_summary("reels_test");
}
