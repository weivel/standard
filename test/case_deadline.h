#ifndef WEIVEL_STANDARD_TEST_CASE_DEADLINE_H
#define WEIVEL_STANDARD_TEST_CASE_DEADLINE_H

typedef void (*case_body)(void);

/**
 * Runs one case of a suite under its own deadline. The case is named, flushed, before it starts, and a case that
 * outlives its deadline ends the process naming it, so a hang says which case it was instead of meeting the runner's
 * timeout in silence.
 */
void run_case(const char *name, case_body body, unsigned deadline_milliseconds);

#endif
