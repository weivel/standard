#ifndef WEIVEL_STANDARD_WIRE_STAGED_H
#define WEIVEL_STANDARD_WIRE_STAGED_H

/**
 * @file
 * The staged form: how a binding hands the wire engine (`weivel/wire_engine.h`) the values of a call, and reads them
 * back, without reading C memory. Frozen on its own and independent of the wire: no change of `weivel/wire.h` reaches
 * it, so the wire may change how it carries a value and this form does not move.
 *
 * A part (inputs, answers or refusal) is its parameters in the description's order, the context never among them,
 * and a SIZE another parameter names as its count left out, since the count before the elements is it. Every integer
 * is little-endian and nothing is aligned, so a `DataView` or a byte slice reads a value where it lies. Each kind:
 *
 * - U32: 4 bytes. U64, I64 and SIZE: 8 bytes. F64: 8 bytes, its IEEE 754 bits.
 * - TEXT and BYTES: a `u32` byte length, WEIVEL_STANDARD_WIRE_STAGED_NULL for NULL, then the bytes; a text well-formed
 *   UTF-8 holding no NUL.
 * - TEXTS: a `u32` count, WEIVEL_STANDARD_WIRE_STAGED_NULL for NULL, then that many TEXTs.
 * - STRUCT: its members in order, without the leading `size`, a STORAGE member, or a SIZE another member names as its
 *   `count`.
 * - POINTER: one byte, 0 for NULL and 1 for one, then its element.
 * - ARRAY: a `u32` count, then its elements.
 * - VALUE: one byte, its weivel_standard_value_kind, then for a BOOLEAN one byte, 0 or 1; for a NUMBER 8 bytes, a
 *   finite double; for a TEXT a `u32` length and the bytes; for a LIST a `u32` count then its nodes; for a RECORD a
 *   `u32` count then, per entry, a `u32` key length, the key and its node.
 * - HANDLE: a `u64` reference, 0 for NULL.
 * - DEFINITION and DESCRIBED_DEFINITION: a `u64` reference, 0 for NULL, then a `u32` count `n` of the operations its
 *   description lists and the offered mask, `ceil(n / 8)` bytes, bit `i % 8` of byte `i / 8` set when operation `i` is
 *   offered.
 * - DESCRIPTION: a `u64` reference, 0 for NULL.
 *
 * An answer parameter is staged as its value: a U32 answer as 4 bytes, a struct answer as the struct. The engine
 * checks what a binding staged as it checks bytes from another process (limits, UTF-8, counts), so a binding's mistake
 * is refused with a path and never reaches the peer.
 */

/** A TEXT, BYTES or TEXTS length or count standing for NULL. */
#define WEIVEL_STANDARD_WIRE_STAGED_NULL 0xFFFFFFFFu

#endif
