#ifndef WEIVEL_STANDARD_WIRE_DESCRIBED_H
#define WEIVEL_STANDARD_WIRE_DESCRIBED_H

#include "wire_reader.h"

#include "weivel/description.h"

/**
 * Reads a DESCRIPTION, a presence byte then its canonical form, into `slot` as a `const weivel_standard_description *`:
 * while measuring it checks the bytes and takes what the description and its layout need; while filling it builds the
 * description in the block, lays it out and checks it (weivel_standard_wire_decode says how). Counts the reader's
 * holdings when one is present.
 */
int weivel_standard_wire_read_description(wire_reader *reader, void *slot, const weivel_standard_field_path *path);

/**
 * Lays a description built in the block out, each struct by the local one of its name or by this platform's C rules,
 * then checks it, and answers in `*made` it or the local description defining the same definition.
 */
int weivel_standard_wire_lay_out(wire_reader *reader, weivel_standard_description *description,
                                 unsigned char *marks, size_t *alignments, const weivel_standard_description **made,
                                 const weivel_standard_field_path *path);

#endif
