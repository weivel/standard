# The text of a library's contracts

A library that serves function tables carries, inside itself, a text saying what each table is: its operations, their
parameters, the structs and enums they reach. `include/weivel/contracts.h` states the form and holds the reader, and
`src/contracts_read.c` with the `contract_*.c` files beside it is the code. The reader makes each contract into the
struct of [descriptions.md](descriptions.md), the same one a compiler lays out from a header, so a binding reads one
thing whatever the library was written in.

## Why a text, and why inside

A generated C source needs a C compiler in every library's build. A text needs only that a language can store bytes and
export one function, `const char *f(void)`, which every language that compiles to machine code can. No line of the form
names a language, and nothing here lists the ones a library may be written in.

The text stands in the library and not in a file beside it, since a file can be paired with another build of the
library, and a call through the wrong table ends the program. What can still disagree is an author's own code with the
author's own text: a different number of functions shows in the table's `size`, while two functions of equal arguments in
each other's place show only in a test that calls them.

## Offsets are computed, never written

The text names members in order and says no offset and no size. The reader lays each struct out by the rule C compilers
follow for a plain struct: members in order, each at its own alignment, a definition's functions after its members. The
library runs in the process that reads its text, so the platform is the same and one text is right on all. That code is
`src/natural_layout.c`, which also lays out a description received from another process ([wire.md](wire.md)). The
`text_offsets` tests hold every text of `test/contracts` against the offsets the compiler chose for its headers, on every
platform CI builds.

## What a set is

`weivel_standard_read_contracts` answers a set, each contract found by its id. What it
answers is valid until the set is released: the contracts of a library are valid until its host closes the library, and
nothing hands them out beyond that. Every contract has passed `weivel_standard_description_check` before the set is
answered, and a text with one fault gives no set at all.

A contract says where its table comes from: an exported function named there and nowhere else, plugins that implement
it, or the library itself, which makes one for each plugin at run time.

## What a host holds a library to

Two functions hold the rules, so that every host refuses the same library for the same reason.
`weivel_standard_library_check` compares the declaration with the text: the same contracts, each in the list its table
belongs in, at the same revision. `weivel_standard_library_check_tables` then takes the table each service's function
answered: it is there, its `size` is the one the text comes to, and no two services have the same. Finding the symbols is
the host's, and one that is missing its to refuse. `weivel-library check` asks both as a host does.

## What the reader refuses

A fault is refused with the number of its line. The check of a description names a place by position, such as
`operations[1].parameters[1].release`, which stays the refusal's path; the detail puts the line it leads to in front.
What is wrong and how to put it right is told in the words of the text, such as "the count of the member `items` names
nothing beside it", since an author without C has no `size_t` to name and no `NULL` to set. Whoever fills the struct in C
gets the same fault in the struct's words. `src/description_faults.c` holds both for every fault, side by side, and
`test/contracts_words_test.c` looks for a word of C in the answer to every small edit of two texts.

Beyond a word, kind or column it does not know, it refuses another order than the form's, anything given twice, one
function answering two contracts, a definition that reaches itself, one nothing reaches, and a text without its last
line, which counts the lines before it.

These limits bound what a text can cost. They may rise and never fall, and a text at every one of them is read on a
stack of 128 KiB:

| what | at most |
|---|---|
| contracts in a text | 1024 |
| lines in a contract, a definition nested in several counted in each | 16384 |
| structs in a definition | 1024 |
| structs held by value, one inside the other | 32 |
| definitions nested below a contract's own, one inside the other | 8 |
| structs one behind the other that an input of a cancelling operation leads through | 64 |

`test/fuzz/contracts_read_fuzz.c` is a libFuzzer harness for the reader, built with `-DWEIVEL_STANDARD_FUZZ=ON` under
clang and begun from the texts of `test/contracts`.

## For an author

`weivel-library` is for whoever writes a library in any language:

- `check <library.json> [<library>]` loads the library beside the declaration, or the one named, and says whether the
  declaration and the text agree, every function is exported, each table has the size the text gives it and answers one
  contract, and each contract copied from the standard says what the standard's does. A copy without its `of` line is
  refused when it is named like a contract of the standard's or of the same text.
- `layout` prints every size and offset on this machine, and every number of an enum's entry, of the standard's own structs ([structs.md](structs.md)) or of a
  library's or a text's.
- `header` writes a C header of the contracts, which `weivel-describe` reads back as the same text when each struct
  stands in the text after those it needs. Structs that point at each other in a ring never can, and their header is
  valid C that `weivel-describe` refuses. A name C or C++ keeps for itself, and one name for two things, is
  refused.
  - `header --from <header> <type>`, as often as needed and before the declaration or the text, leaves a type to a
    header of your own: a struct, an enum or a handle the text names. The made header includes yours and does not
    declare the type, nor any struct or handle it is made of, since your header has to declare those as well.
  - An enum such a struct holds the number of stays in the made header, since your struct holds a `uint32_t` and does
    not need the enum. When your header declares it, name it with a `--from` of its own.
  - `header --status <header> <type>` names what your operations answer instead of `weivel_status`, which leaves out
    `weivel/core.h`. Its numbers must be those of `weivel_status`, whatever you call them: 0 done, 1 nothing to answer,
    2 a malformed call, 3 refused, 4 out of memory. A host reads the number, and nothing can see that yours means
    another.
  - The made header checks yours when it is compiled as C11 (`/std:c11` for MSVC) or C++11, on each machine anew: the
    size of each struct left to you, the place and size of each member, the number of each enum's entry, and the size
    of the status. A member of another kind of the same size passes. So does an extra member that fits into padding,
    which is harmless, since every place stays. `weivel-describe --text` over your header and the made one, with
    `--status` and `--refusal` naming your types, writes the text again to compare those, its structs in the order the
    headers declare them; it does not see the size or the numbers of a status.
- `text` prints the text a library carries.
- `call [--caller older|newer] [--wait <seconds>] <library.json> [<library>] <calls>` checks the library as `check` does,
  then calls it through its own text as [a file of calls](calls.md) says and compares every answer.

A text may be written by hand, by a generator of the library's language, or by `weivel-describe --text` from a C header
([descriptions.md](descriptions.md)). Two things only its author can keep true:

- **A revision too low for what the copy holds is accepted.** `check` lets a copy of an earlier revision pass when all it
  says still stands, since a later revision only adds. It knows the newest revision alone, so a copy that says
  `of weivel.config 1` and holds what revision 2 added passes as well. A plugin built from it asks for revision 1, may be
  given a host at revision 1, and misses what it was built with. Copy a contract whole from one text, its `of` line
  included, and never change the number by hand.
- **The arguments of a function** are held to the text by a test that calls it, and by nothing else. `call` is that test
  for a library in any language.

## Kept for good

The header lists the six rules by which the form grows. `test/contracts/form-1.contracts` is a text of form 1 with every
word of it and marked lines at every depth. It is never changed, and every later reader must read it as this one does.
