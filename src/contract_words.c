#include "contract_words.h"

#include "allocation.h"
#include "report.h"
#include "same_text.h"

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

const char *const weivel_standard_kind_words[] = {
    "none",   "u32",     "u64",   "i64",   "f64",    "size",    "text",    "texts",      "bytes",       "struct",
    "pointer", "array",  "value", "handle", "context", "storage", "definition", "description", "described-definition"};
const char *const weivel_standard_role_words[] = {"none", "input", "answer", "refusal"};
const char *const weivel_standard_return_words[] = {"none", "status", "nothing"};

_Static_assert(COUNT_OF(weivel_standard_kind_words) == WEIVEL_STANDARD_DESCRIBED_LAST + 1, "a kind has no word");
_Static_assert(COUNT_OF(weivel_standard_role_words) == WEIVEL_STANDARD_DESCRIBED_ROLE_LAST + 1, "a role has no word");
_Static_assert(COUNT_OF(weivel_standard_return_words) == WEIVEL_STANDARD_DESCRIBED_RETURN_LAST + 1,
               "a return has no word");

static int number_of(const char *const *words, size_t count, const char *word, uint32_t *number) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (same_text(words[at], word)) {
            *number = (uint32_t)at;
            return 1;
        }
    }
    return 0;
}

int weivel_standard_kind_of_word(const char *word, uint32_t *number) {
    return number_of(weivel_standard_kind_words, COUNT_OF(weivel_standard_kind_words), word, number);
}

int weivel_standard_role_of_word(const char *word, uint32_t *number) {
    return number_of(weivel_standard_role_words, COUNT_OF(weivel_standard_role_words), word, number);
}

int weivel_standard_return_of_word(const char *word, uint32_t *number) {
    return number_of(weivel_standard_return_words, COUNT_OF(weivel_standard_return_words), word, number);
}

char *weivel_standard_words_but_none(const char *const *words, size_t count) {
    char *joined = weivel_standard_format_text("%s", words[1]);
    size_t at;
    for (at = 2; at < count && joined != NULL; at++) {
        char *longer = weivel_standard_format_text("%s, %s", joined, words[at]);
        weivel_standard_memory_release(joined);
        joined = longer;
    }
    return joined;
}
