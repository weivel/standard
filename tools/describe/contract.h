#ifndef WEIVEL_DESCRIBE_CONTRACT_H
#define WEIVEL_DESCRIBE_CONTRACT_H

/**
 * @file
 * The text side of weivel-describe: one contract made from a model, and several texts put together into the one a library
 * carries.
 */

#include <stddef.h>

#include "weivel/contracts.h"

#include "model.h"
#include "written.h"

/**
 * What a contract is to be: its id, its definition and where its table comes from. `elsewhere` are the texts of other
 * libraries, each definition of a contract of theirs copied from there when this one nests it.
 */
typedef struct describe_contract_request {
    const char *id;
    const char *definition;
    /** A weivel_standard_contract_table. */
    uint32_t table;
    /** The function answering the table of an ANSWERED contract. */
    const char *answered_by;
    const weivel_standard_contracts *const *elsewhere;
    size_t elsewhere_count;
} describe_contract_request;

/**
 * Whether one of the texts describes `definition` as a contract, which the model then names as described elsewhere; never
 * the requested definition itself.
 */
int describe_is_elsewhere(const describe_contract_request *request, const char *definition);

/**
 * Writes the text of the one contract into the empty `text`. REFUSED, at the definition, when its header states no
 * `@revision`, when a definition it nests is a contract of its own that no text of `elsewhere` holds, or when it reaches
 * itself; when the headers declare a nested contract otherwise than the text holding it; and as describe_reach_of
 * refuses. REFUSED with no file when the texts say two things of one contract, when two versions of one definition meet
 * in what is nested, and when the reader refuses what was written or reads it otherwise.
 */
describe_outcome describe_contract(const describe_model *model, const describe_contract_request *request,
                                   written_text *text, describe_refusal *refusal);

/**
 * Writes one text of every contract of `parts` into the empty `text`, in their order. REFUSED, with no file, when the
 * reader refuses the whole, as for a contract two of them hold.
 */
describe_outcome describe_join(const weivel_standard_contracts *const *parts, size_t count, written_text *text,
                               describe_refusal *refusal);

#endif
