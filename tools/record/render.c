#include "record.h"

#include <string.h>

static record_verdict read_described(record_describe describe, void *context, const char *symbol,
                                     weivel_standard_contract *contract, written_text *why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status;
    uint32_t described;
    contract->description = describe(context, symbol);
    if (contract->description == NULL) {
        written_put(why, "the library exports no `%s` answering a description of %s", symbol, contract->id);
        return RECORD_UNREADABLE;
    }
    status = weivel_standard_description_check(contract->description, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        written_put(why, "the description of %s is refused: %s", contract->id,
                    refusal.detail == NULL ? "" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return status == WEIVEL_STATUS_OUT_OF_MEMORY ? RECORD_OUT_OF_MEMORY : RECORD_UNREADABLE;
    }
    described = written_description(contract->description).revision;
    if (described != contract->revision) {
        written_put(why, "%s is declared at revision %u and its header says %u: make `@revision` and the declaration agree",
                    contract->id, (unsigned)contract->revision, (unsigned)described);
        return RECORD_UNREADABLE;
    }
    return RECORD_SAME;
}

record_verdict record_read_declared(const weivel_standard_library *library, record_describe describe, void *context,
                                    weivel_standard_contract *contracts, size_t *count, written_text *why) {
    record_verdict verdict = RECORD_SAME;
    size_t at;
    *count = 0;
    for (at = 0; verdict == RECORD_SAME && at < library->service_count; at++) {
        const weivel_standard_library_service *service = &library->services[at];
        weivel_standard_contract served = {service->id, service->revision, WEIVEL_STANDARD_CONTRACT_ANSWERED, NULL,
                                           NULL};
        if (library->descriptions[at] != NULL) {
            served.answered_by = service->functions[0].symbol;
            verdict = read_described(describe, context, library->descriptions[at], &served, why);
            contracts[(*count)++] = served;
        }
    }
    for (at = 0; verdict == RECORD_SAME && at < library->contract_count; at++) {
        const weivel_standard_library_contract *contract = &library->contracts[at];
        weivel_standard_contract published = {contract->capability, contract->revision,
                                              WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS, NULL, NULL};
        verdict = read_described(describe, context, contract->description, &published, why);
        contracts[(*count)++] = published;
    }
    return why->failed ? RECORD_OUT_OF_MEMORY : verdict;
}

static int is_described(const weivel_standard_library *library, size_t at) {
    return library->descriptions[at] != NULL || library->services[at].function_count == 0;
}

/** A service nothing describes: its functions, each by its name, its kind and the facts it reads. */
static void put_functions(written_text *text, const weivel_standard_library_service *service) {
    size_t at;
    written_put(text, "contract %s %u\n", service->id, (unsigned)service->revision);
    for (at = 0; at < service->function_count; at++) {
        const weivel_standard_library_function *function = &service->functions[at];
        written_put(text, "function %s %s %u\n", function->name,
                    function->kind == WEIVEL_STANDARD_FUNCTION_BYTES ? "bytes" : "definition",
                    (unsigned)function->context);
    }
}

/** What the library carries, without the last line, which counts again once its functions follow. */
static void put_carried(written_text *text, const char *carried) {
    const char *line = carried;
    while (*line != '\0') {
        size_t length = strcspn(line, "\r\n");
        if (strncmp(line, "end ", 4) != 0) {
            written_put(text, "%.*s\n", (int)length, line);
        }
        line += length;
        line += *line == '\r';
        line += *line == '\n';
    }
}

static record_verdict put_contracts(const record_source *source, written_text *text, written_text *why) {
    size_t at;
    written_begin(text);
    for (at = 0; at < source->contract_count; at++) {
        const weivel_standard_contract *contract = &source->contracts[at];
        const char *unnamed = written_contract(text, contract, source->origin, source->context);
        if (unnamed != NULL) {
            written_put(why, "%s nests `%s`, a contract of its own, and only a text can say which: name in `describedBy` "
                        "the function answering the library's text",
                        contract->id, unnamed);
            return RECORD_UNREADABLE;
        }
    }
    return RECORD_SAME;
}

record_verdict record_render(const record_source *source, written_text *text, written_text *why) {
    record_verdict verdict = RECORD_SAME;
    size_t at;
    if (source->carried != NULL) {
        put_carried(text, source->carried);
    } else {
        verdict = put_contracts(source, text, why);
    }
    for (at = 0; at < source->library->service_count; at++) {
        if (!is_described(source->library, at)) {
            put_functions(text, &source->library->services[at]);
        }
    }
    written_end(text);
    return text->failed || why->failed ? RECORD_OUT_OF_MEMORY : verdict;
}
