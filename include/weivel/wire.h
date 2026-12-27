#ifndef WEIVEL_STANDARD_WIRE_H
#define WEIVEL_STANDARD_WIRE_H

/**
 * @file
 * The wire: how a described call crosses between two host processes. A frame carries one message, and the codec turns
 * one part of an operation's call (its inputs, its answers or its refusal) into bytes and back by walking the
 * operation's description, so every language writes and reads the same bytes from its own objects and no layout of
 * one process ever reaches the other. `weivel/wire_endpoint.h` is the default transport the frames travel over.
 *
 * The encoding, version WEIVEL_STANDARD_WIRE_VERSION. Every integer is little-endian.
 *
 * - Frame: a `u32` length counting every byte after itself, then a `u32` kind (weivel_standard_wire_kind), a `u64`
 *   call id, a `u32` operation index into the description's `operations`, a `u32` status (a weivel_status), and the
 *   payload, so a frame's header is WEIVEL_STANDARD_WIRE_HEADER_SIZE bytes.
 * - U32 is 4 bytes, U64, I64 and F64 (its IEEE 754 bits) 8, and a SIZE 8, as a `u64`.
 * - A TEXT is one byte, 0 for NULL and 1 for a text, then for a text a `u32` byte length and its bytes, well-formed
 *   UTF-8 holding no NUL. TEXTS is one byte, 0 for NULL and 1 for texts, then for texts a `u32` count and that many
 *   TEXTs. BYTES is one byte, 0 for NULL and 1 for bytes, then for bytes a `u32` length and the bytes. So NULL and
 *   empty differ as they do in one process: an empty TEXTS or BYTES arrives as a pointer that is not NULL.
 * - A POINTER is one byte, 0 for NULL and 1 for one, then its element. An ARRAY is a `u32` count then its elements.
 *   A NULL ARRAY crosses as a count of 0 and arrives as NULL. A SIZE member or parameter another one
 *   names as its `count` does not cross: the count before the elements is it, and the reader writes it there.
 * - A STRUCT is its members in the description's order. A struct's leading `size` (a U32 member named `size` at
 *   offset 0) does not cross, since it is layout: the reader sets its own `sizeof` in a struct it makes and keeps the
 *   consumer's in one the consumer handed in. A STORAGE member does not cross either: the reader fills it with what
 *   it allocated for the answer holding it, or NULL.
 * - A VALUE node is one byte, its weivel_standard_value_kind, then for a BOOLEAN one byte, 0 or 1; for a NUMBER 8
 *   bytes, a finite double; for a TEXT a `u32` length and the bytes; for a LIST a `u32` count then its nodes; for a
 *   RECORD a `u32` count then, per entry, a `u32` key length, the key, and its node. NONE is only ever a root.
 * - A HANDLE is a `u64` id, 0 for NULL, which the caller's weivel_standard_wire_handles maps.
 * - A DEFINITION or a DESCRIBED_DEFINITION is one byte saying whose it is (weivel_standard_wire_whose): 0 for NULL;
 *   1, the sender's, then its `u64` id, a `u32` count `n` of the operations its description lists, and the
 *   operations it offers in `ceil(n / 8)` bytes, bit `i % 8` of byte `i / 8` set when the definition holds operation
 *   `i` within its `size`, every bit past `n` clear and every release's set; 2, the receiver's own, then the `u64` id the receiver gave it.
 *   A DEFINITION is described by the nested description its `type` names; a DESCRIBED_DEFINITION by the DESCRIPTION
 *   member its `type` names, which a decode reads first whatever their order, and which must be present when the
 *   definition is.
 * - A DESCRIPTION is a presence byte, then its canonical form: the `definition` as a TEXT; a `u32` count of types,
 *   each its name and a `u32` count of members, each its name, `u32` kind, `u32` element and the TEXTs `type`,
 *   `count` and `release`; a `u32` count of enums, each its name and a `u32` count of entries, each its name and `u32`
 *   number; a `u32` count of operations, each its name, `u32` return and a `u32` count of parameters, each its name,
 *   `u32` kind, `u32` role, `u32` element and the three TEXTs; `blocking` then `borrowing`, each a `u32` count and its
 *   names; a `u32` count of `cancels`, each its `operation` and `cancelled` as TEXTs and a `u32` count of copies, each
 *   its `to` and `from` as TEXTs; a `u32` count of nested `definitions`, each in the same form. No offset, size or first
 *   shape crosses: the reader lays the description out itself (weivel_standard_wire_decode) and checks it.
 * - An ANSWER that names a release and reaches a DEFINITION, a DESCRIPTION or a DESCRIBED_DEFINITION crosses a `u64`
 *   id before its value: the id the answering side keeps the answer under, 0 exactly when it holds none of them that
 *   is not NULL.
 * - Parts: the inputs are every INPUT parameter in order, and a release's one HANDLE; the answers every ANSWER
 *   parameter in order; the refusal the REFUSAL parameter's struct. The context never crosses. A release of an answer
 *   that may hold a definition crosses with no part: its frame carries the answer's id (docs/wire.md).
 *
 * What never crosses: CONTEXT and STORAGE, each side supplying its own. Every other kind crosses.
 *
 * Trust. A description is the local library's, checked; bytes are the other process's, and nothing in them is
 * trusted: every length and count is checked against what is left of the payload and against the limits before
 * anything is allocated, a decode allocates at most one block per parameter and one list of the definitions it
 * holds, all sized by a first pass over the bytes and counted together against the memory limit (a refusal's path
 * text, made only for the refusal returned, aside), and nothing it reads makes it read outside the payload or write
 * outside what it allocated, whatever the width of `size_t`.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/**
 * The wire's version. Two processes speaking different versions refuse each other at the first frame. Version 5 answers
 * WEIVEL_STATUS_OUTCOME_UNKNOWN, which a program of version 4 would tell its caller as refused.
 */
#define WEIVEL_STANDARD_WIRE_VERSION 5u

/** The bytes of a frame before its payload: length, kind, call id, operation index and status. */
#define WEIVEL_STANDARD_WIRE_HEADER_SIZE 24u

/** The largest frame, its length prefix included, a reader takes and a writer makes, unless limits say less. */
#define WEIVEL_STANDARD_WIRE_FRAME_LIMIT (64u * 1024u * 1024u)

/**
 * The most nodes one decoded or encoded part may hold, each struct, element, text, handle and value node counting
 * one, so a count cannot make a reader loop or allocate past it.
 */
#define WEIVEL_STANDARD_WIRE_NODE_LIMIT (4u * 1024u * 1024u)

/** The most bytes a decoded part may take in memory, since a node of a few wire bytes can take many in memory. */
#define WEIVEL_STANDARD_WIRE_MEMORY_LIMIT (256u * 1024u * 1024u)

/**
 * How deep a part may nest, each struct reached through a pointer or an array, and each value node, one step. The
 * walk is recursive, so the deepest part a peer may send must fit the stack of whichever thread reads it: measured,
 * 200 levels encode and decode within 128 KiB in an MSVC Debug build, the hungriest, so a 256 KiB stack holds them
 * twice over. A value tree crossing the wire is held to it too, below the event bus's 1000, which would need about
 * 640 KiB of stack there.
 */
#define WEIVEL_STANDARD_WIRE_DEPTH_LIMIT 200u

/**
 * The most nodes one description crossing may count (each type, member, enum, entry, operation, parameter, listed
 * name and nested description one), since checking and laying one out costs more than its bytes: the description
 * check compares names pairwise.
 */
#define WEIVEL_STANDARD_WIRE_DESCRIPTION_NODE_LIMIT 4096u

/** The most structs any one description crossing, or one nested in it, may hold. */
#define WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT 256u

/**
 * The most descriptions one part may carry, not counting those nested in them. Each costs its reader a check whose
 * name comparisons grow with the square of a list's length, measured at 0.155 s for one of 4000 members in an MSVC
 * Debug build, so a part is held to a few such checks rather than as many as its bytes could hold; an answer carries
 * one or two.
 */
#define WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART 8u

/** What a frame is. 0 is no kind. The kinds are append-only. */
typedef enum weivel_standard_wire_kind {
    /** A call of `operation`, its payload the inputs; it is answered under the same call id. */
    WEIVEL_STANDARD_WIRE_CALL = 1,
    /** The answer to a call: `status` the operation's, the payload its answers on OK, its refusal on REFUSED. */
    WEIVEL_STANDARD_WIRE_ANSWER = 2,
    /** A call never answered, as a handle's release. */
    WEIVEL_STANDARD_WIRE_ONE_WAY = 3,
    /** What one side exports, which the other reads first. Its payload is the export's, not this codec's. */
    WEIVEL_STANDARD_WIRE_LIST = 4,
    /**
     * The handshake's frames, before any other on a connection: each side's nonce and its HMAC proof of the secret,
     * which never crosses itself (`weivel/wire_endpoint.h`).
     */
    WEIVEL_STANDARD_WIRE_HELLO = 5,
    /**
     * A call of `operation` of a definition the receiver handed across, lent or answered; its payload is the `u64`
     * id of that definition, then the inputs part. Answered by ANSWER under the same call id.
     */
    WEIVEL_STANDARD_WIRE_DEFINITION_CALL = 6,
    /** A release in a definition the receiver handed across; its payload is the `u64` id, then a ONE_WAY's. */
    WEIVEL_STANDARD_WIRE_DEFINITION_ONE_WAY = 7,
    /**
     * Ends holdings of a definition the receiver handed across: the `u64` id, the `u64` id of the call it crossed in,
     * one byte saying which side numbered that call (1 the receiver, 2 the sender), and a `u32` count of the holdings
     * of that call it ends (docs/wire.md).
     */
    WEIVEL_STANDARD_WIRE_RELEASE = 8,
    /**
     * From an export after its list: entries it withdrew and entries it added, each under an index never reused on the
     * connection (docs/wire.md).
     */
    WEIVEL_STANDARD_WIRE_LIST_UPDATE = 9,
    /** From an import: the `u32` index of an entry withdrawn, once it holds nothing of that entry any more. */
    WEIVEL_STANDARD_WIRE_WITHDRAWN = 10
} weivel_standard_wire_kind;

/** The highest kind published. */
#define WEIVEL_STANDARD_WIRE_KIND_LAST WEIVEL_STANDARD_WIRE_WITHDRAWN

/** Whose a definition crossing is, its first byte on the wire. */
typedef enum weivel_standard_wire_whose {
    /** NULL: no definition. */
    WEIVEL_STANDARD_WIRE_NOBODYS = 0,
    /** The sender's, under an id from its own table; the receiver stands in for it. */
    WEIVEL_STANDARD_WIRE_SENDERS = 1,
    /** The receiver's own, handed across earlier under the id it gave it. */
    WEIVEL_STANDARD_WIRE_RECEIVERS = 2
} weivel_standard_wire_whose;

/** A frame's header, as weivel_standard_wire_frame_begin writes it and weivel_standard_wire_frame_parse reads it. */
typedef struct weivel_standard_wire_header {
    uint32_t size;
    /** A weivel_standard_wire_kind. */
    uint32_t kind;
    uint64_t call;
    uint32_t operation;
    /** A weivel_status. */
    uint32_t status;
} weivel_standard_wire_header;

/**
 * Bytes the wire writes into, grown through the standard's allocator and reused across calls: a call appends to
 * `length`, so a caller keeping one buffer allocates only while its messages grow. Empty with every field zero but
 * `size`; freed with weivel_standard_wire_buffer_release. First shape ends at `capacity`.
 */
typedef struct weivel_standard_wire_buffer {
    uint32_t size;
    uint8_t *bytes;
    size_t length;
    size_t capacity;
} weivel_standard_wire_buffer;

/** Frees a buffer's bytes and leaves it empty with its `size` kept; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_buffer_release(weivel_standard_wire_buffer *buffer);

/**
 * What one part may take. Zero, or a field beyond `size`, means the default; a limit above its default is held to the
 * default. NULL limits mean every default. First shape ends at `depth`.
 */
typedef struct weivel_standard_wire_limits {
    uint32_t size;
    /** The most bytes a frame may hold; default WEIVEL_STANDARD_WIRE_FRAME_LIMIT. */
    size_t frame_bytes;
    /** The most nodes a part may hold; default WEIVEL_STANDARD_WIRE_NODE_LIMIT. */
    size_t nodes;
    /** The most bytes a decoded part may take; default WEIVEL_STANDARD_WIRE_MEMORY_LIMIT. */
    size_t memory_bytes;
    /** How deep a part may nest; default WEIVEL_STANDARD_WIRE_DEPTH_LIMIT. */
    uint32_t depth;
} weivel_standard_wire_limits;

/**
 * Appends a frame's header to `buffer`, its length left to weivel_standard_wire_frame_end. The payload is what is
 * appended after it, by weivel_standard_wire_encode or by the caller.
 *
 * @param header Required; its `size` reaches its first shape, ending at `status`.
 * @return OK; MALFORMED for a NULL argument, a header below its first shape or a kind outside the published ones;
 * OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_frame_begin(weivel_standard_wire_buffer *buffer,
                                                                   const weivel_standard_wire_header *header);

/**
 * Writes the length of the frame begun at `start` in `buffer`, which ends at the buffer's end.
 *
 * @param start where weivel_standard_wire_frame_begin began it: the buffer's `length` before that call.
 * @param limits NULL for every default.
 * @return OK; MALFORMED for a NULL buffer, a `start` that begins no header inside it, or a frame past the limit.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_frame_end(weivel_standard_wire_buffer *buffer, size_t start,
                                                                 const weivel_standard_wire_limits *limits);

/**
 * Reads one whole frame: `bytes` are exactly the frame, its length prefix included, as a transport read it.
 *
 * @param header filled with the frame's header, within its own `size`. Required.
 * @param payload set to the payload inside `bytes`, NULL when it is empty. Required.
 * @return OK; MALFORMED for a NULL argument, fewer bytes than a header, a length prefix that does not count the rest
 * of `bytes`, or a kind outside the published ones.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_frame_parse(const uint8_t *bytes, size_t length,
                                                                   weivel_standard_wire_header *header,
                                                                   const uint8_t **payload, size_t *payload_length);

/** Which part of an operation's call crosses. */
typedef enum weivel_standard_wire_part {
    WEIVEL_STANDARD_WIRE_INPUTS = 1,
    WEIVEL_STANDARD_WIRE_ANSWERS = 2,
    WEIVEL_STANDARD_WIRE_REFUSAL = 3
} weivel_standard_wire_part;

/**
 * How a handle, a definition and a held answer cross: the side that hands one across names it by an id, and the other
 * side finds what it stands for by that id. Each side keeps its own table, which the codec never sees, and checks
 * there that an id names what the codec asks for: a handle of the type it is given, a definition, never a handle
 * under a definition's id. NULL, or a NULL function, refuses every thing of its kind the call meets. First shape ends
 * at `find`; a caller compiled before the later functions holds none, refusing what needs them.
 *
 * A decode calls `find`, `find_definition` and `held_answer` only once every byte of the part is known to be whole
 * and every description crossing in it has been laid out and passed its check; `find_definition` and `held_answer`
 * after every `find`. So a decode refused after the first `find_definition` was refused by one of these functions,
 * or by the description one of them recorded, and the caller undoes what it made for the earlier ones.
 *
 * An encode of a part reaching a definition first walks the whole part naming nothing, measuring it with every
 * definition counted at the sender's size, and reserves the buffer for it; only then does it call `name_definition`
 * and `hold_answer`, in the part's order. So a refused encode either named nothing, or was refused by one of these
 * two functions, and the caller undoes what it named and kept for the calls before the one that refused. A part whose
 * definitions are all the receiver's own may then be refused at the frame limit by those few bytes it would not
 * have taken.
 */
typedef struct weivel_standard_wire_handles {
    uint32_t size;
    void *context;
    /**
     * Names the id `handle`, never NULL, crosses as: never 0, which is NULL's. Called while encoding.
     *
     * @param type the handle's type, as the description names it.
     * @return OK with `*id`; anything else refuses the encode, OUT_OF_MEMORY passed on as itself.
     */
    weivel_status (*identify)(void *context, const char *type, void *handle, uint64_t *id);
    /**
     * Finds what the id, never 0, stands for on this side. Called while decoding, once the bytes are known to be
     * whole, so a refused decode has called it for no handle of a part that could not be read.
     *
     * @return OK with `*handle`, never NULL; anything else refuses the decode, OUT_OF_MEMORY passed on as itself.
     */
    weivel_status (*find)(void *context, const char *type, uint64_t id, void **handle);
    /**
     * Names a definition, never NULL, crossing while encoding: whose it is and its id, never 0. A definition this
     * side stands in for, handed back, is the receiver's (WEIVEL_STANDARD_WIRE_RECEIVERS) under the id the receiver
     * gave it; any other is the sender's.
     *
     * @param description what describes it: the nested description a DEFINITION names, or the description beside a
     * DESCRIBED_DEFINITION.
     * @return OK with `*whose` and `*id`; anything else refuses the encode, OUT_OF_MEMORY passed on as itself.
     */
    weivel_status (*name_definition)(void *context, const weivel_standard_description *description,
                                     const void *definition, uint32_t *whose, uint64_t *id);
    /**
     * Finds what a definition crossing stands for here: for the sender's, the stand-in for its id, made or found, laid
     * out by `description` and offering the operations `offered` marks; for the receiver's own, the definition it
     * handed across under that id. It must answer in `*recorded` the description it holds for that id: for the
     * receiver's own, the one recorded when it was handed across; for a stand-in already held, the one it was made
     * by; for a stand-in made now, `description` itself. The decode refuses an answer recording none, and one
     * recording a description not canonically equal to `description`, so a table can never stand a definition in by
     * one description for bytes written by another. For a DESCRIBED_DEFINITION the decode then writes `*recorded`
     * into the DESCRIPTION member beside it, so the pair the consumer reads is the one recorded.
     *
     * @param offered the bitmask the sender sent, `offered_length` bytes; NULL and 0 for the receiver's own.
     * @return OK with `*definition`, never NULL, and `*recorded`; anything else refuses the decode, OUT_OF_MEMORY
     * passed on.
     */
    weivel_status (*find_definition)(void *context, const weivel_standard_description *description, uint32_t whose,
                                     uint64_t id, const uint8_t *offered, size_t offered_length,
                                     const weivel_standard_description **recorded, const void **definition);
    /**
     * Keeps an answer that holds a definition, its release deferred, under an id, never 0, while encoding.
     *
     * @param parameter the answer's index among the parameters after the context.
     * @return OK with `*id`; anything else refuses the encode, OUT_OF_MEMORY passed on.
     */
    weivel_status (*hold_answer)(void *context, size_t parameter, const void *answer, uint64_t *id);
    /**
     * Records the id, never 0, the other side keeps an answer it decoded under, which its release crosses with.
     *
     * @return OK; anything else refuses the decode, OUT_OF_MEMORY passed on.
     */
    weivel_status (*held_answer)(void *context, size_t parameter, const void *answer, uint64_t id);
} weivel_standard_wire_handles;

/**
 * A description made ready to cross: checked, its names resolved, and every operation that crosses checked to reach
 * nothing that never crosses. Opaque; it reads the description it was made from, which must outlive it. Immutable once
 * made, so one contract serves any number of threads at once.
 */
typedef struct weivel_standard_wire_contract weivel_standard_wire_contract;

/**
 * Makes a contract, and one for each of its nested descriptions. An operation crosses when it answers a STATUS, when
 * it is a release whose one parameter is a HANDLE, which crosses as a one-way frame, or when it releases an answer
 * that may hold a definition, which the answering side keeps until that release crosses; any other release of an
 * answer, and every release of a refusal, never crosses, since the side that called the provider releases each such
 * answer as soon as it is encoded.
 *
 * @param description checked here with weivel_standard_description_check first. Required.
 * @param contract set to the contract. Required.
 * @param refusal the caller's empty refusal, or NULL for none; on REFUSED its `path` names the parameter
 * (`operations[1].parameters[2]`) or the member (`types[3].members[0]`) that cannot cross, code INVALID_VALUE, its
 * detail naming the operation and the member by name; on MALFORMED the description check's refusal.
 * @return OK; MALFORMED for a NULL argument, a description the check refuses, or a refusal below its first shape or
 * still holding one, left as it was; REFUSED when an operation that crosses reaches a CONTEXT, which the check
 * leaves only where no part reaches it, or when two members or parameters name one count; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_contract_make(const weivel_standard_description *description,
                                                                     weivel_standard_wire_contract **contract,
                                                                     weivel_standard_refusal *refusal);

/** Frees a contract; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_contract_release(weivel_standard_wire_contract *contract);

/** 1 when the operation at `operation` crosses, as weivel_standard_wire_contract_make says; 0 otherwise. */
WEIVEL_STANDARD_API int weivel_standard_wire_operation_crosses(const weivel_standard_wire_contract *contract,
                                                               size_t operation);

/** 1 when the operation is named in its description's `borrowing`; 0 otherwise. */
WEIVEL_STANDARD_API int weivel_standard_wire_operation_borrows(const weivel_standard_wire_contract *contract,
                                                               size_t operation);

/** 1 when the operation releases an answer that may hold a definition, crossing with no part; 0 otherwise. */
WEIVEL_STANDARD_API int weivel_standard_wire_operation_releases_a_held_answer(
    const weivel_standard_wire_contract *contract, size_t operation);

/**
 * 1 when the answer at `parameter`, its index among the parameters after the context, names a release and reaches a
 * DEFINITION, a DESCRIPTION or a DESCRIBED_DEFINITION, so it crosses with a held answer's id; 0 otherwise.
 */
WEIVEL_STANDARD_API int weivel_standard_wire_answer_is_held(const weivel_standard_wire_contract *contract,
                                                            size_t operation, size_t parameter);

/**
 * 1 when an operation that crosses reaches a DEFINITION, a DESCRIPTION or a DESCRIBED_DEFINITION, so a call of it may
 * call back across its connection and a program reads that connection on a thread that makes no call; 0 otherwise.
 */
WEIVEL_STANDARD_API int weivel_standard_wire_contract_reaches_definitions(const weivel_standard_wire_contract *contract);

/** The ready contract of the nested description whose `definition` is `definition`, owned by `contract`, or NULL. */
WEIVEL_STANDARD_API const weivel_standard_wire_contract *weivel_standard_wire_contract_nested(
    const weivel_standard_wire_contract *contract, const char *definition);

/** The description a contract was made from, or NULL for a NULL contract. */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_wire_contract_description(
    const weivel_standard_wire_contract *contract);

/**
 * Writes which operations a definition offers, as a crossing carries them: bit `i % 8` of byte `i / 8` set when the
 * definition holds operation `i` of `description` within the `size` it begins with, every other bit clear.
 *
 * @param description checked with weivel_standard_description_check first. Required.
 * @param definition Required.
 * @param mask exactly `ceil(n / 8)` bytes for the description's `n` operations, `mask_length` saying so.
 * @return OK; MALFORMED for a NULL argument, a description the check refuses, a `mask_length` of another size, or a
 * definition whose `size` is below its first shape; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_offered(const weivel_standard_description *description,
                                                               const void *definition, uint8_t *mask,
                                                               size_t mask_length);

/**
 * Whether two descriptions have the same canonical form, `blocking` and `cancels` aside: their fingerprints are equal.
 *
 * @return OK with `*equal`; MALFORMED, `*equal` 0, for a NULL argument or a description the check refuses.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_descriptions_equal(
    const weivel_standard_description *first, const weivel_standard_description *second, int *equal);

/**
 * Encodes one part of a call of `operation`, appending it to `buffer`, which is left as it was on any answer but OK.
 *
 * `arguments` holds one pointer per parameter after the context, in the description's order, each at what C passes
 * for that parameter, as a variable holding it: a `uint32_t` for a U32 input, a `const char *` for a TEXT input, a
 * `const T *` for a POINTER, a `T *` for a HANDLE input, a `const T *` for a DEFINITION input; a `uint32_t *` for a
 * U32 answer, a `const char **` for a TEXT answer, a `T *` for an answered struct, a `weivel_standard_value_tree *` for
 * a VALUE answer, a `T **` for a HANDLE answer, a `const T **` for a DEFINITION answer, and a `T *` for the refusal.
 * Only the part's parameters, and the SIZEs counting them, are read. A struct reached through a pointer that begins
 * with its `size` is read only within that size, as the size convention says. A DESCRIPTION is checked with
 * weivel_standard_description_check before it is written.
 *
 * @param handles NULL when the part holds no HANDLE.
 * @param limits NULL for every default; the frame limit bounds the buffer's whole length.
 * @param refusal the caller's empty refusal, or NULL for none; filled on MALFORMED with the path of what could not be
 * encoded, the parameter's name first, as `sample.tags[3]`.
 * @return OK, having appended nothing for a part the operation holds no parameter of; MALFORMED for a NULL contract,
 * buffer or `arguments`, an operation that does not cross, a part outside the three, or a value the encoding cannot
 * hold (a NULL counted array beside a count above zero, a count past a `u32`, a value tree value.h refuses, past a
 * limit, a handle, definition or answer the handles refuse, a definition lacking a release its description lists, a
 * described definition beside a NULL description, or a description the check refuses or past the description limits);
 * OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_encode(const weivel_standard_wire_contract *contract,
                                                              size_t operation, weivel_standard_wire_part part,
                                                              void *const *arguments,
                                                              const weivel_standard_wire_handles *handles,
                                                              const weivel_standard_wire_limits *limits,
                                                              weivel_standard_wire_buffer *buffer,
                                                              weivel_standard_refusal *refusal);

/**
 * Decodes one part of a call of `operation` from `payload`, which it must fill exactly.
 *
 * `arguments` is as weivel_standard_wire_encode takes it, the decode writing what it reads. An input is written into
 * the variable its pointer names: a scalar as itself, a text, an array or a struct as a pointer into memory the
 * decode allocated. An answer is written into what the variable holds: a scalar or a text into the consumer's
 * `uint32_t *` or `const char **`, a struct into the consumer's struct within its `size`, a tree into the consumer's
 * weivel_standard_value_tree, a handle into the consumer's `T **` and a definition into its `const T **`. A refusal is
 * written into the consumer's refusal, which may be NULL, the decode then reading the bytes and writing nothing. A
 * definition is what weivel_standard_wire_handles' `find_definition` answers.
 *
 * A DESCRIPTION is laid out by the reader, in the block of the parameter holding it: a struct whose name the
 * contract's own description, or one nested in it, gives a struct must have the same canonical form, its members
 * compared in order and each struct they name by the same rule, and takes that struct's offsets, size and first
 * shape; a description whose `definition` one of those descriptions defines must be canonically equal to it and is
 * that description; any other struct is laid out by this platform's C rules, its members in order each at its
 * alignment, a definition's function pointers after its members, its first shape the whole struct. The result passes
 * weivel_standard_description_check or the part is refused.
 *
 * `storages` holds one pointer per parameter after the context, each set to the one block the decode allocated for
 * that parameter, or NULL when it allocated none; the caller frees each with weivel_standard_wire_storage_release
 * once the call is done with it. An answered struct or tree that holds a STORAGE member within its `size` holds its
 * block there instead, its entry left NULL, so the release for that answer frees it.
 *
 * @param handles NULL when the part holds no HANDLE.
 * @param limits NULL for every default.
 * @param refusal the caller's empty refusal, or NULL for none; filled on MALFORMED with the path of what could not be
 * read and why, the parameter's name first, as `sample.tags[3]`, and "" for bytes left after the part.
 * @return OK; MALFORMED for a NULL contract, `arguments` or `storages`, an operation that does not cross, a part
 * outside the three, an answer or tree below its first shape or NULL, or bytes that are not this part of this operation
 * (ending early or late, a length past what is left, a count past a limit, a presence byte other than 0 or 1, a text
 * holding NUL or ill-formed UTF-8, a value tree value.h refuses, a SIZE past `size_t`, a whose byte other than 0, 1
 * or 2, an offered mask with a bit past its operations or a release clear, a held answer's id that is 0 beside a
 * definition or not 0 beside none, a description past the description limits, laid out to what the check refuses or
 * differing from one the contract names alike, or a handle, definition or answer the handles refuse), with nothing
 * allocated, every entry of `storages` NULL and each answer left as it was, though an input's
 * variable may have been written; OUT_OF_MEMORY likewise.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_decode(const weivel_standard_wire_contract *contract,
                                                              size_t operation, weivel_standard_wire_part part,
                                                              const uint8_t *payload, size_t payload_length,
                                                              void *const *arguments,
                                                              const weivel_standard_wire_handles *handles,
                                                              const weivel_standard_wire_limits *limits,
                                                              void **storages, weivel_standard_refusal *refusal);

/** The bytes of a contract's fingerprint. */
#define WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES 32

/**
 * The SHA-256 of the ASCII label `weivel.wire.fingerprint.2` and its terminating 0 byte, then the description's
 * canonical form as a DESCRIPTION crosses, without its presence byte and with `blocking` and `cancels` left out: every
 * name, kind, element, role, return, enum number and named count, type and release, `borrowing` and the nested
 * `definitions`, in the description's order, and no offset or size, so it is the same in every process and on every
 * platform that describes the same contract, and differs when a revision of the contract adds, drops, renames or
 * retypes anything.
 * Two programs exchanging calls hand their fingerprints to the handshake (`weivel/wire_endpoint.h`), since the
 * encoding is positional and reads a revision it does not share as garbage. `blocking` takes no part, since it decides
 * how a call is made and not what its bytes mean, nor does `cancels`, which decides what the serving side does when a
 * connection drops.
 *
 * @param description checked with weivel_standard_description_check first. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on MALFORMED.
 * @return OK with `out`; MALFORMED for a NULL argument or a description the check refuses; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_fingerprint(
    const weivel_standard_description *description, uint8_t out[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES],
    weivel_standard_refusal *refusal);

/** Frees one block a decode allocated; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_storage_release(void *storage);

/**
 * How the staged form (`weivel/wire_staged.h`) names what it carries by reference, for weivel_standard_wire_stage and
 * weivel_standard_wire_unstage. First shape ends at `find_description`.
 */
typedef struct weivel_standard_wire_staged_references {
    uint32_t size;
    void *context;
    /**
     * Maps a HANDLE, a DEFINITION and a DESCRIBED_DEFINITION to and from the `u64` reference it is staged as, as the
     * wire's handles map ids: a definition is named WEIVEL_STANDARD_WIRE_SENDERS with its reference, and found by its
     * reference, the offered mask the staged bytes carry handed to `find_definition`. NULL when the part holds none.
     */
    const weivel_standard_wire_handles *handles;
    /** Names the reference a description, never NULL, is staged as; never 0, which is NULL's. */
    weivel_status (*identify_description)(void *context, const weivel_standard_description *description,
                                          uint64_t *reference);
    /** Finds the description a reference, never 0, names; it must outlive the call it is found in. */
    weivel_status (*find_description)(void *context, uint64_t reference,
                                      const weivel_standard_description **description);
} weivel_standard_wire_staged_references;

/**
 * Stages one part of a call of `operation`: reads `wire`, which it must fill exactly, as weivel_standard_wire_decode
 * reads it, and appends what it read to `buffer` in the staged form, as the engine hands it to a binding. What a
 * binding stages can so be checked against the wire bytes another process sends, and back. An answer's held id, which
 * the staged form leaves out, is read and dropped. The C memory between the two forms is freed before it answers.
 *
 * @param wire_handles the handles the wire's ids are found by; NULL when the part holds no HANDLE or definition.
 * @param staged how references are named; NULL when the part holds no HANDLE, definition or DESCRIPTION.
 * @param limits NULL for every default, bounding both forms.
 * @param refusal the caller's empty refusal, or NULL for none; filled on MALFORMED with the path of what could not be
 * read or staged.
 * @return OK; MALFORMED for anything weivel_standard_wire_decode or the staged writer refuses, `buffer` left as it was;
 * OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_stage(
    const weivel_standard_wire_contract *contract, size_t operation, weivel_standard_wire_part part,
    const uint8_t *wire, size_t wire_length, const weivel_standard_wire_handles *wire_handles,
    const weivel_standard_wire_staged_references *staged, const weivel_standard_wire_limits *limits,
    weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal);

/**
 * Unstages one part of a call of `operation`: reads `staged_bytes`, which it must fill exactly, in the staged form,
 * checked as the engine checks what a binding staged, and appends it to `buffer` as weivel_standard_wire_encode writes
 * it. An answer that crosses with a held id is kept under the id `wire_handles` names, as the encode keeps it.
 *
 * @param staged how references are found; NULL when the part holds no HANDLE, definition or DESCRIPTION.
 * @param wire_handles the handles the wire's ids are named by; NULL when the part holds no HANDLE or definition.
 * @return as weivel_standard_wire_stage.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_unstage(
    const weivel_standard_wire_contract *contract, size_t operation, weivel_standard_wire_part part,
    const uint8_t *staged_bytes, size_t staged_length, const weivel_standard_wire_staged_references *staged,
    const weivel_standard_wire_handles *wire_handles, const weivel_standard_wire_limits *limits,
    weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal);

#endif
