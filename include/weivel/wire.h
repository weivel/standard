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
 *   UTF-8 holding no NUL. TEXTS is a `u32` count then that many TEXTs. BYTES is a `u32` length then the bytes.
 * - A POINTER is one byte, 0 for NULL and 1 for one, then its element. An ARRAY is a `u32` count then its elements.
 *   A NULL TEXTS, BYTES or ARRAY crosses as a count of 0 and arrives as NULL. A SIZE member or parameter another one
 *   names as its `count` does not cross: the count before the elements is it, and the reader writes it there.
 * - A STRUCT is its members in the description's order. A struct's leading `size` (a U32 member named `size` at
 *   offset 0) does not cross, since it is layout: the reader sets its own `sizeof` in a struct it makes and keeps the
 *   consumer's in one the consumer handed in. A STORAGE member does not cross either: the reader fills it with what
 *   it allocated for the answer holding it, or NULL.
 * - A VALUE node is one byte, its weivel_standard_value_kind, then for a BOOLEAN one byte, 0 or 1; for a NUMBER 8
 *   bytes, a finite double; for a TEXT a `u32` length and the bytes; for a LIST a `u32` count then its nodes; for a
 *   RECORD a `u32` count then, per entry, a `u32` key length, the key, and its node. NONE is only ever a root.
 * - A HANDLE is a `u64` id, 0 for NULL, which the caller's weivel_standard_wire_handles maps.
 * - Parts: the inputs are every INPUT parameter in order, and a release's one HANDLE; the answers every ANSWER
 *   parameter in order; the refusal the REFUSAL parameter's struct. The context never crosses.
 *
 * What never crosses: CONTEXT (each side has its own), an input or answered DEFINITION, a DESCRIPTION and a
 * DESCRIBED_DEFINITION. A contract reaching any of them from an operation that crosses is refused whole, so a
 * description either crosses or cannot be exported at all.
 *
 * Trust. A description is the local library's, checked; bytes are the other process's, and nothing in them is
 * trusted: every length and count is checked against what is left of the payload and against the limits before
 * anything is allocated, a decode allocates at most one block per parameter, sized by a first pass over the bytes,
 * and nothing it reads makes it read outside the payload or write outside what it allocated.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/** The wire's version. Two processes speaking different versions refuse each other at the first frame. */
#define WEIVEL_STANDARD_WIRE_VERSION 1u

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
    WEIVEL_STANDARD_WIRE_HELLO = 5
} weivel_standard_wire_kind;

/** The highest kind published. */
#define WEIVEL_STANDARD_WIRE_KIND_LAST WEIVEL_STANDARD_WIRE_HELLO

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
 * How a handle crosses: the side that answered it names it by an id, and the other side finds what it stands for by
 * that id. Each side keeps its own table, which the codec never sees. NULL, or a NULL function, refuses every HANDLE
 * the call meets. First shape ends at `find`.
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
} weivel_standard_wire_handles;

/**
 * A description made ready to cross: checked, its names resolved, and every operation that crosses checked to reach
 * nothing that never crosses. Opaque; it reads the description it was made from, which must outlive it. Immutable once
 * made, so one contract serves any number of threads at once.
 */
typedef struct weivel_standard_wire_contract weivel_standard_wire_contract;

/**
 * Makes a contract. An operation crosses when it answers a STATUS, or when it is a release whose one parameter is a
 * HANDLE, which crosses as a one-way frame; a release of an answer or a refusal never crosses, since the side that
 * called the provider releases each answer as soon as it is encoded.
 *
 * @param description checked here with weivel_standard_description_check first. Required.
 * @param contract set to the contract. Required.
 * @param refusal the caller's empty refusal, or NULL for none; on REFUSED its `path` names the parameter
 * (`operations[1].parameters[2]`) or the member (`types[3].members[0]`) that cannot cross, code INVALID_VALUE, its
 * detail naming the operation and the member by name; on MALFORMED the description check's refusal.
 * @return OK; MALFORMED for a NULL argument, a description the check refuses, or a refusal below its first shape or
 * still holding one, left as it was; REFUSED when an operation that crosses reaches a CONTEXT, a DEFINITION, a
 * DESCRIPTION or a DESCRIBED_DEFINITION, or when two members or parameters name one count; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_wire_contract_make(const weivel_standard_description *description,
                                                                     weivel_standard_wire_contract **contract,
                                                                     weivel_standard_refusal *refusal);

/** Frees a contract; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_contract_release(weivel_standard_wire_contract *contract);

/** 1 when the operation at `operation` crosses, as weivel_standard_wire_contract_make says; 0 otherwise. */
WEIVEL_STANDARD_API int weivel_standard_wire_operation_crosses(const weivel_standard_wire_contract *contract,
                                                               size_t operation);

/**
 * Encodes one part of a call of `operation`, appending it to `buffer`, which is left as it was on any answer but OK.
 *
 * `arguments` holds one pointer per parameter after the context, in the description's order, each at what C passes
 * for that parameter, as a variable holding it: a `uint32_t` for a U32 input, a `const char *` for a TEXT input, a
 * `const T *` for a POINTER, a `T *` for a HANDLE input; a `uint32_t *` for a U32 answer, a `const char **` for a TEXT
 * answer, a `T *` for an answered struct, a `weivel_standard_value_tree *` for a VALUE answer, a `T **` for a HANDLE
 * answer, and a `T *` for the refusal. Only the part's parameters, and the SIZEs counting them, are read. A struct
 * reached through a pointer that begins with its `size` is read only within that size, as the size convention says.
 *
 * @param handles NULL when the part holds no HANDLE.
 * @param limits NULL for every default; the frame limit bounds the buffer's whole length.
 * @param refusal the caller's empty refusal, or NULL for none; filled on MALFORMED with the path of what could not be
 * encoded, the parameter's name first, as `sample.tags[3]`.
 * @return OK, having appended nothing for a part the operation holds no parameter of; MALFORMED for a NULL contract,
 * buffer or `arguments`, an operation that does not cross, a part outside the three, or a value the encoding cannot
 * hold (a NULL counted array beside a count above zero, a count past a
 * `u32`, a value tree value.h refuses, past a limit, or a handle the handles refuse); OUT_OF_MEMORY.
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
 * weivel_standard_value_tree, and a handle into the consumer's `T **`. A refusal is written into the consumer's
 * refusal, which may be NULL, the decode then reading the bytes and writing nothing.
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
 * holding NUL or ill-formed UTF-8, a value tree value.h refuses, a SIZE past `size_t`, or a handle the handles
 * refuse), with nothing allocated, every entry of `storages` NULL and each answer left as it was, though an input's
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
 * The SHA-256 of a description's canonical form: every name, kind, element, role, return, enum number and named
 * count, type and release, in the description's order, and no offset or size, so it is the same in every process
 * and on every platform that describes the same contract, and differs when a revision of the contract adds, drops,
 * renames or retypes anything. Two programs exchanging calls hand their fingerprints to the handshake
 * (`weivel/wire_endpoint.h`), since the encoding is positional and reads a revision it does not share as garbage.
 * The nested `definitions` and `answered_by` take no part.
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

#endif
