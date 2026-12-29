# Revisions and the record

A plugin is built with contracts, a language's and those of the services and capabilities it uses, and must go on
running when a host updates them. So each contract has its own number, its revision, and one rule: a revision only adds
to the one before it. A change that takes away or alters is another contract under another id, `<id>.2` after `<id>`,
offered beside the first for as long as plugins use it.

## Where the number stands

A header states it once, `@revision <number>` in the doc of the definition struct, from 1, and it covers every struct
the definition reaches. `weivel-describe` writes it into the text; a library's declaration states
the same number for each service and each contract it publishes (`revision`, see [library.md](library.md)), so a program
can say what it offers without loading anything, and a host loads no library whose two numbers differ. A plugin's
manifest names each contract it was built with and at which revision (`contracts`, see [manifests.md](manifests.md)), and
the core's `weivel_supports` compares the two. The standard's own services state theirs in their headers.

A description made at run time, or received from another program, says 0, no revision. The number is no part of the
canonical form, so two programs built with different revisions of one contract still agree on its fingerprint only when
the contract is the same in fact.

## The record

A number is only worth what holds it, so a library commits a record: a text naming, for every contract it declares,
each operation, parameter, struct member and enum entry, and where each first shape ends. `cmake/weivel_record.cmake`
provides `weivel_test_contracts(<target> DECLARATION <library.json> RECORD <file>)`, which adds, beside two others
([descriptions.md](descriptions.md)), a test comparing the built library with the record through `weivel-record`. It fails, naming the place, when

- a contract, an operation, a member or an enum entry that was recorded is gone, moved or of another kind, an
  operation takes or answers something else, or a first shape ends elsewhere;
- a struct without a `size` grew, a struct held by value or in an array grew, or a member begins in the padding that
  ended its struct before, which an earlier `size` already covers;
- anything was added and the revision was not raised.

`weivel-record write` records what was added once the test asks for it, and refuses to record what breaks. `weivel-record
replace` records anything: it is for a contract nobody outside its own projects was built with yet, and the commit
that uses it says so. An operation that begins or ceases to block, or gains a cancel, is recorded and breaks nothing,
since every binding reads both from the description it is given.

The record is [the text](contracts.md) a library carries, as it carries it, and after it each service of bytes functions,
which no text describes, by its functions. The function answering a table may change without a new revision, since
only the library's own text names it, while a table that comes from somewhere else is a break. A nested contract may be
copied again at a later revision, never at an earlier one. A line an older reader may pass over breaks nothing, and
adding or changing one still asks for a new revision.

A record of an earlier form, which has no first and last line, is not read. `weivel-record replace` writes it anew and
compares nothing, so a break in the same change would go unseen: first run the `weivel-record` that wrote the record and
see it find nothing broken, then replace the record in a commit that holds nothing else.

The record holds no offset and no size, so one is right on every platform. The standard holds its own services to one,
`contracts/recorded.contracts`, from the declaration beside it. `weivel.scope` and `weivel.host` are not in it, since each
library serving one carries that contract itself. `weivel.host` has a record of its own, `test/hosting/recorded.contracts`,
beside a library of the tests that serves it and nothing else; `weivel.scope` has none yet.
