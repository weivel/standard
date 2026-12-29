#ifndef WEIVEL_STANDARD_TEST_HOSTING_H
#define WEIVEL_STANDARD_TEST_HOSTING_H

#if !defined(HOSTING_BUILDING)
#define HOSTING_API
#elif defined(_WIN32)
#define HOSTING_API __declspec(dllexport)
#else
#define HOSTING_API __attribute__((visibility("default")))
#endif

/** The definition its text names, whose operations are never called. */
HOSTING_API const void *hosting_definition(void);

#endif
