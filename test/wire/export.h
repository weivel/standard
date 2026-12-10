#ifndef WEIVEL_STANDARD_TEST_WIRE_EXPORT_H
#define WEIVEL_STANDARD_TEST_WIRE_EXPORT_H

/**
 * @file
 * The export macro of `weivel_standard_wire_probe`, the shared test library that answers the descriptions of
 * `probe.h` and `refused.h`, so the conformance kit and every language's codec load the same contracts the standard's
 * own wire tests use.
 */

#if defined(_WIN32)
#if defined(WIRE_PROBE_BUILDING)
#define WIRE_PROBE_API __declspec(dllexport)
#else
#define WIRE_PROBE_API __declspec(dllimport)
#endif
#else
#define WIRE_PROBE_API __attribute__((visibility("default")))
#endif

#endif
