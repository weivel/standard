#ifndef WEIVEL_STANDARD_CONTRACT_ORIGINS_H
#define WEIVEL_STANDARD_CONTRACT_ORIGINS_H

#include "weivel/contracts.h"

/**
 * The id of the contract `nested`, a description a definition of the set nests, was copied from, as its `of` line says;
 * NULL for one without that line. For the standard's own tools: a program needs the revision alone.
 */
const char *weivel_standard_contract_origin(const weivel_standard_contracts *contracts,
                                            const weivel_standard_description *nested);

#endif
