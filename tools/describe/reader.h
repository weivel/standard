#ifndef WEIVEL_DESCRIBE_READER_H
#define WEIVEL_DESCRIBE_READER_H

/**
 * @file
 * The reader of weivel's description grammar. It is not a C parser: it reads the few forms a weivel definition is
 * written in and refuses everything else, so a header it accepts is described whole or not at all.
 *
 * Read and skipped: block and line comments (a `/` `**` comment documents the declaration that follows it, and a
 * preprocessor line between them drops it), preprocessor lines with their continuations (every branch of a
 * conditional is read; one that may move a struct's members, a `#pragma` not known to be harmless, `_Pragma`, `__pragma`
 * or an include of `pshpack*.h`, is refused), `extern "C" {` and its `}`, and a function declaration
 * `<identifiers and *> name(...);`, export macros included. At the top level nothing else is read but:
 *
 * - `typedef struct <name> <name>;`, an opaque handle unless the same name is given a body, which is refused;
 * - `typedef struct <name> { <members> } <name>;`;
 * - `typedef enum <name> { <entry> [= <number>], ... } <name>;`, a number being decimal or hex and below 2^32, one left
 *   out being the previous one plus one, the first 0.
 *
 * A member or a parameter is `[const] <identifier> [const] {* [const]} <name>`, resolved by kind:
 *
 * - `uint32_t`, `uint64_t`, `int64_t`, `double`, `size_t` by value; `const char *` a text; `const char *const *` texts
 *   and `const uint8_t *` bytes, each with its count; a struct of the scanned headers by value, or the value type;
 * - `const T *`, T a struct that is no definition or the value type, a POINTER, or an ARRAY when a count counts it;
 *   `const S *`, S a scalar above other than size_t, an ARRAY and never uncounted;
 * - `H *` or `const H *` for an opaque handle H, a handle input as a parameter;
 * - `const D *`, D a definition of the scanned headers or one named as described elsewhere, a DEFINITION, as a
 *   member or as a parameter's input, which the caller hands in for the call; a parameter answers one as
 *   `const D **`;
 * - as a member only: `void *context` in a definition and `void *storage`;
 * - as a member only, `const weivel_standard_description *` a DESCRIPTION, known by name as the value type is, and
 *   `const void *` a DESCRIBED_DEFINITION, a definition known only when it is answered, described by the DESCRIPTION
 *   beside it (see Descriptions below); a parameter taking either is refused;
 * - as a parameter only: `void *context` first; a non-const `S *`, S a struct, an answer, or the refusal when S is the
 *   refusal type, which only the last parameter may be (an operation whose last parameter is not of the refusal
 *   type, as weivel_standard_paths' are, has no refusal); `<tree> *` a value answer; `const char **` a text answer;
 *   a non-const pointer to a scalar a scalar answer; `H **` a handle answer.
 *
 * A type is named by its typedef name, never spelled with `struct`, `union` or `enum`, but for one form: inside
 * `typedef struct <tag> { ... } <tag>;` a member may spell its own struct `struct <tag>`, as C requires before the
 * typedef name exists, read exactly as `<tag>` is, so `const struct <tag> *` is a POINTER, or an ARRAY with its
 * count, of the struct holding it. `struct <tag>` held by value, which would leave the struct no finite size, is
 * refused.
 *
 * Counts. A TEXTS or an ARRAY named N is counted by the size_t beside it named `N_count`, N less a trailing `ies`
 * then `y_count` (`entries` by `entry_count`), N less a trailing `s` then `_count` (`tags` by `tag_count`), or
 * `count`; BYTES named N by `N_length` or `length`. Exactly one may exist, a candidate that is not a size_t is
 * refused, and a size_t counts one thing at most. A size_t named `<x>_count` or `<x>_length` that counts nothing is
 * refused, so a name that misses its array never passes as an unrelated size, unless it is `<x>_length` beside a
 * text `<x>` or a parameter answered through `size_t *`, which counts nothing beside it by design.
 *
 * Descriptions. A DESCRIBED_DEFINITION named N is described by the DESCRIPTION beside it named `N_description` or
 * `description`. Exactly one may exist, a candidate that is not a DESCRIPTION is refused, and a DESCRIPTION describes
 * one definition at most.
 *
 * Enums. A uint32_t holds an enum E of the scanned headers when its own doc names E, a parameter's own doc being its
 * `@param` paragraph. Otherwise, the doc of its struct, or of its operation up to the first `@` tag, is split into
 * clauses at each `;` and at each `.` followed by a space or the end, in order; a clause naming E binds it to the one
 * uint32_t the clause names in backticks, or, when the clause names no member or parameter in backticks at all, to
 * the only uint32_t there is that holds no enum yet (a leading `size` never does). Refused as ambiguous: an own doc or
 * a clause naming two enums, a clause backticking two uint32_t, a clause backticking none when two uint32_t hold no
 * enum yet, and one uint32_t bound to two enums. Refused as unbound, since the uint32_t would otherwise be described
 * as a plain number: a clause naming an enum that no item of its struct or operation holds once every clause is
 * bound, as one backticking only items that are not uint32_t does, and the own doc of an item that is no uint32_t
 * naming an enum, an array of uint32_t included, whose elements a description never binds to one. A role type, the
 * status, the refusal, the value or the tree type, is never an enum a doc names here, so a doc saying an operation
 * answers the status binds nothing and is not refused, though the status is an enum.
 *
 * Definitions. A struct with function pointers is a definition: `uint32_t size; void *context;`, then only function
 * pointers, each an operation `<status> (*name)(void *context, <parameters>)` or a release
 * `void (*name)(void *context, T *x)`. A release names the type it frees, a definition holding at most one per type.
 * A handle, input or answer, and a value tree answer always name the release of the same definition freeing them,
 * and are refused without one. A struct answer or a refusal names it when the definition has one, and is refused
 * without one only when its struct holds storage: a `void *storage` or a handle, directly or through a struct it
 * holds or points at; an answer that owns nothing has no release. A text or scalar answer has none.
 *
 * Blocking. An operation whose doc carries the tag `@blocking`, its reason after it, may block; a release carrying
 * it is refused. Borrowing. An operation whose doc carries the tag `@borrows` lends the definitions handed to it for
 * the call alone, and is listed in the description's `borrowing`; a release carrying it is refused, and one handed no
 * definition is refused by the description check when the library is loaded.
 *
 * Cancels. An operation whose doc carries `@cancels <operation> [<to>=<from> ...]`, then prose, cancels a running call
 * of the operation it names, of the same definition, which is no release: called with inputs copied from that call, it
 * makes the call answer soon. The pairs are the words after the name that hold `=`, and they end at the first word that
 * holds none. Each `<to>` and `<from>` is a path: an input parameter's name, then `.member` through each pointer to a
 * struct, as `argument.token`. The operation takes as inputs only scalars, texts and pointers to structs whose members
 * are scalars, texts or such pointers, no struct reaching itself and none reached twice; each scalar or text it takes,
 * a leading `size` aside, is copied from the same path of the cancelled operation's inputs unless a pair names another,
 * and must be one of the same kind and, for a `uint32_t`, the same enum. Every copy is resolved here and listed in the
 * description's `cancels`. Refused: a release or a `@blocking` operation carrying the tag, a tag naming no operation of
 * the definition, a release or the tagged operation itself, a second tag on one operation, a word holding `=` that is
 * no `<to>=<from>`, a pair whose `<to>` is no scalar or text the operation takes or is named twice, a copy whose source
 * is no scalar or text of the cancelled operation's inputs or of another kind or enum, an input no copy can fill, and
 * two operations cancelling one.
 *
 * Revisions. A definition's doc may carry `@revision <number>`, once: which revision of its contract the header declares,
 * from 1, which the description then says. It covers every struct the definition reaches, so a tag on a struct that is no
 * definition is refused. Without it the description says 0, no revision.
 *
 * Shapes. A struct whose first member is `uint32_t size` must say `First shape ends at `<member>`` in its doc (or
 * `first shape ends at`, as after "Its"), the member or a definition's operation, two such lines agreeing; a struct
 * without a leading size must not.
 */

#include <stddef.h>

#include "model.h"

/**
 * Reads every header in `paths`, in order, into the empty `model`, and resolves it with `names`. On REFUSED the model
 * is released and the refusal filled; on OUT_OF_MEMORY both are left empty.
 */
describe_outcome describe_read(describe_model *model, const char *const *paths, size_t path_count,
                               const describe_names *names, describe_refusal *refusal);

/**
 * The same over headers already in memory: `texts[i]` of `lengths[i]` bytes, read as the file `paths[i]`, for the
 * tests and for a caller that has the bytes.
 */
describe_outcome describe_read_texts(describe_model *model, const char *const *paths, const char *const *texts,
                                     const size_t *lengths, size_t count, const describe_names *names,
                                     describe_refusal *refusal);

#endif
