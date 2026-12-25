# Descriptions

A language that cannot read a C header still has to call a library's definitions. The description is how: a static,
read-only value a library answers for one definition, listing its structs and enums, every member with its offset and
size, and every operation with its parameters, so a binding reconstructs the layout from data. The types are in
`include/weivel/description.h`, the check in `src/description.c`, and the program that writes descriptions in
`tools/describe/`.

## What a description says

A description is the definition's struct, the structs and enums its operations reach, and its operations, each with its
parameters in call order and what each is to the call: an input read during the call, an answer filled on success and
freed by a named release, or the refusal. Every parameter and member has a kind (a scalar, a text, texts, bytes, a
struct, a pointer, a counted array, a value tree, a handle, a context, an answer's storage, a definition, a
description, or a definition described by the description beside it). The kinds, roles and return forms are
append-only, and a binding that meets one it does not know refuses the whole description rather than binding part of
it.

Two things a binding needs beyond layout. An operation that may block is named in `blocking`, so a binding whose callers
must not wait calls it away from its calling thread. A header marks such an operation with the `@blocking` tag
([weivel-describe](#weivel-describe)); among the standard's own services every operation of config and of secrets but
a release carries it, and the host's `tick` ([services.md](services.md#config-secrets-paths-and-log)). What a language does with
`blocking` is its own, stated in each language implementation's own docs and gathered in one table in weivel's `docs/languages/reaching-c.md`. A member or a parameter that holds a definition names the
definition's own description, nested whole inside this one, so an answer can carry a definition and the binding binds it
in the same pass.

A parameter may also hand a definition in: an input of kind DEFINITION is one the caller made in its own language, as
a plugin hands `weivel.events` the listener it wants called (`weivel/events.h`). The provider copies what it keeps of
it, the struct included, and how long it may call through that copy is read from the description, as
[How long a definition handed in lives](#how-long-a-definition-handed-in-lives) says. A binding builds such a
definition from its own callable and the nested description, which is why a definition is the one kind of input that
names a description of its own.

A definition whose struct is known only when it is answered, as one a provider makes for one plugin, travels in a
struct as a DESCRIBED_DEFINITION beside the DESCRIPTION member that describes it, its `type` naming that member. A
binding checks that description with `weivel_standard_description_check` before it reads anything of it, binds the
definition through it, and never reads its `answered_by`: no function can answer a definition made at run time, so
pairing the right description with the definition is the provider's, as putting the right definition in a DEFINITION
member is. Both kinds are members only, never parameters.

A counted member, TEXTS, BYTES or an ARRAY, that is NULL is empty beside a count of zero. NULL beside a count above
zero is the provider's fault and never read as empty: a binding reading such a member of an answer refuses the whole
answer and releases it as any answer it could not read, so a consumer never mistakes a provider's broken list for an
empty one.

A struct may point at its own type, or at one reaching it, through a pointer or an array, as a tree of blocks holds its
blocks (a header can only say the first, see [below](#as-a-text)), so a binding following one walks a struct it may
already be inside. A struct holding itself by value has no finite size and is refused.

## How long a definition handed in lives

A provider may call a definition handed to it after the call that handed it in has returned:

- never, when that call answered anything but OK, or its operation is named in the description's `borrowing`, which
  `weivel-describe` fills from the `@borrows` tag, so a visitor handed in on every call is let go at each answer;
- otherwise until every handle the call answered has been released, when it answered at least one: the HANDLEs among
  its answers that are not NULL, those in the structs its answers reach included, each occurrence counting once, so a
  pointer answered twice is a handle of each answer holding it and is released once for each;
- otherwise until the definition it was handed to is released.

So `weivel.events`' listener lives until its subscription's release has returned, as its header says. An operation
that keeps only the latest of what it is handed should answer a handle for it, or every one it was handed stays held
until the definition is released.

## How long an answer lives

An answer is the consumer's while a release is named for it: it lives until the consumer hands it to that release.
An answer whose operation names no release for it, a text, or a struct or a tree answered without one, is the
provider's, and stays valid until the definition that answered it is released; a definition answered so lives as
long. An answer that must live less declares a release, which is what releases are for. The release of a struct or of a
value's tree empties it, keeps the `size` its caller set, and does nothing for an empty one or for NULL, whatever
library it is in; the release of a handle is called once for each time the handle was answered, and never with NULL. A scalar is copied and has
no life of its own. A binding that copies such an answer, out of another binding's memory or out of bytes as a mirror
does, keeps its copy as long, and may keep one copy of every equal answer of the same parameter of the same
operation, so an operation polled again and again does not grow it.

## What a dropped connection cancels

A call a provider serves across a connection that drops is waited out before what it held is released
([wire.md](wire.md)), and a call that waits for something, as the relay's `wait` does, would hold that drop until it
answered on its own. A cancel is an ordinary operation of the contract (the relay's `cancel(ticket)`), and the
description's `cancels` says which running call it ends: each names the cancelling `operation`, the `cancelled` one, and
`copies`, each filling one input of the cancel (`to`) from one input of the running call (`from`). A path is an INPUT
parameter's name, then a `.member` step through each POINTER to a struct, as `argument.token`, and ends at a scalar or
a TEXT; a struct's leading `size` is never copied, since whoever fills a struct sets it to the struct's size. On a drop
the engine runs the cancel once for every such call, on the same provider, with inputs copied from the running call's,
ignores its status and releases whatever it answered; a call no cancel ends, or one a cancel cannot find yet, is waited
out as before. A header marks the cancelling operation with the `@cancels` tag ([weivel-describe](#weivel-describe)),
and `weivel-describe` resolves every copy, so a description lists them all and nothing at run time matches names.

The cancelling operation is no release and does not block, answers a STATUS, and takes as inputs only scalars, TEXTs
and POINTERs to structs of them, never an ARRAY, a VALUE, a HANDLE or a DEFINITION, which would hand the running call's
holdings to a second call. Its inputs reach each struct once: a struct reaching itself, or reached by two pointers, is
refused, which keeps the check and every cancel the engine builds linear in the description, and one more than 64
pointers deep is refused, which keeps the walk within a small stack. It may answer and refuse: the engine supplies empty answers and releases what they hold.
Each scalar and TEXT it takes is copied from exactly one of the cancelled operation's inputs, of the same kind and, for
a U32, the same enum. An operation cancels at most one other, never itself, and a running call is cancelled by one
operation at most.

## What a provider must expect of a definition handed to it

Any operation of a definition handed in or answered may answer REFUSED at any time, whatever its contract otherwise
promises: the definition may stand for one in another program that has ended, no longer holds it, or refuses past its
bounds ([wire.md](wire.md)). A call into it may wait without a deadline, and may call back into the provider on another
thread before it answers. So a provider holds no lock across a call into a definition handed to it, and calls one from
no thread that other work waits on.

A refusal carries no definition and no description: a refusal is released as soon as it is read, so nothing it
carried could be kept alive, and the check refuses a REFUSAL whose struct reaches one.

## Trust: the check

A binding calls `weivel_standard_description_check` before it reads anything else of a description, and binds nothing
of one the check refuses. The check is the one place the rules of a well-formed description live: every name is set
and none repeats, every offset lies inside its struct with the size its kind has, every count names a size beside it,
every release names an operation that answers nothing, the definition's struct begins with its `size` (a U32 at
offset 0, which a definition made at run time is written into), every operation takes the context first, every `borrowing`
name is an operation handed a definition, every cancel follows the rules of
[What a dropped connection cancels](#what-a-dropped-connection-cancels), no refusal reaches a definition, and nested descriptions are checked as a
whole and refused when they nest too deeply, so a cycle of descriptions is refused instead of followed. It reads only, and stops at the first fault, whose path it gives (as `types[2].members[1].count` or `cancels[0].copies[1].from`). Putting
the rules here once means no language implementation has to rediscover them, and a malformed description from a
library cannot reach a binding as a wrong pointer arithmetic.

## Which definition: the answering function

A definition is a struct of function pointers that carries no name, so nothing in it says which description is its
own: a library declaring one definition under another's description would load, and a binding would read the one
through the other's layout. So a description a service declares names the function that answers its definition, in
`answered_by`, the same symbol the service declares as its definition. After the check passes, a host calls
`weivel_standard_description_answers` with the definition the service's symbol answered, and loads no service whose
description names no function or one answering another definition. It compares the two definitions' addresses, never
the two functions': a definition is a static struct living until the library unloads, so one function answers the same
pointer every time, while a function's own address may differ between the export table and the library's code.

So one description describes one definition. Two definitions of the same struct served by one library each have their
own description, one more service in the generator's call. `answered_by` is not read when a description is nested in
another's `definitions` or declared by a `contracts` entry, which answer no definition of their own, and the check does
not police it.

## weivel-describe

`weivel-describe` writes a description from a library's own header, so a description is never typed by hand and cannot
drift from the struct it describes. It is not a C parser: it reads the few forms a weivel definition is written in and
refuses everything else, so a header it accepts is described whole or not at all. The accepted forms, the count and
enum binding rules and the `@blocking`, `@borrows`, `@cancels` and `@revision` tags are stated at the head of
`tools/describe/reader.h`; what a revision is, is [revisions.md](revisions.md)'s. It takes a definition
described elsewhere by its symbol, so a library that nests one of the standard's definitions declares that symbol and
does not describe it again. Given the function answering the definition (`--answered-by`), it names it in the
description and declares it, with the export macro, unless a header it read declares it, so a misspelt function is a
link error rather than a NULL at run time; given none, the description names none, as one only ever nested does.

The program writes one C source per service. Every offset and size in it is `offsetof` or `sizeof` of the header's own
type, so the library's compiler fills them and a member the header no longer declares is a compile error. Running a
second time over unchanged headers leaves the source untouched, its modification time included, so nothing built from
it is rebuilt. A refused header exits non-zero, prints the refusal as `<file>:<line>: <message>` and removes any source
an earlier run left, so a stale source never outlives a run that could not replace it.

## As a text

`weivel-describe --text <file> --contract <id> --definition <struct>` writes [the text](contracts.md) of one contract
from the same headers in place of a source, with one of `--answered-by <function>`, `--provided-by-plugins` and
`--made-at-run-time` saying where the table comes from. The definition's header must state an `@revision`. A definition
it nests that is a contract of its own is copied from the text describing it, given with `--text-of`, with that
contract's id and revision, or from another given text that nests it; without either it is refused, since a header does
not say an id. `weivel-describe --join <file> <text>...` puts several texts together into the one a library carries,
without the marked lines (`?`) of a text written by hand. Both write only what the reader accepts and reads back as it
was meant.

Nothing is chosen silently where two sources disagree. A nested contract the headers declare as well must stand there at
the revision and with the content the given text has, since the library is compiled with the header. Two texts that say
different things of one definition, and two versions of one definition meeting in what a contract nests, are refused too.

A preprocessor line that may move a struct's members refuses the header, in either use: a `#pragma` not known to be
harmless, `_Pragma`, `__pragma` or an include of `pshpack*.h`. A header of the project's own that packs what follows its
include is not noticed; the layout test finds it.

Structs that point at each other in a ring cannot be described from a header, because C asks for one of them to be
declared ahead of its body and the reader takes a struct declared without a body for an opaque handle. One struct
pointing at itself is no such ring. Write the text of such a contract by hand, which the reader of texts accepts, or let
one struct name the other by its place in an array instead of pointing at it.

## In a build

`cmake/weivel_describe.cmake` provides `weivel_describe`, which runs the program at build time over named headers and
adds the generated source to a target, each `SERVICE <struct> SYMBOL <symbol>` optionally followed by
`ANSWERED_BY <function>`. The standard uses it for the definitions other definitions nest:
`include/weivel/descriptions.h` exports `weivel_standard_config_description`, `weivel_standard_secrets_description`,
`weivel_standard_paths_description` and `weivel_standard_log_description`, each naming no answering function, and a
library describing a definition that holds one names it as described elsewhere and never describes it again. It also
exports `weivel_standard_events_description`, nesting the listener's: the standard's own event bus makes every
plugin's `weivel.events`, so no library serves it, and each definition is made at run time, so no function answers it.

A library serving one of the standard's services describes it itself, since a description shared by every library
serving the service could name the function of none of them. It runs `weivel_describe` over the standard's header for
that definition, `ANSWERED_BY` its own function and `DESCRIBED_ELSEWHERE` the definitions it nests: a library serving
`weivel.scope` names `weivel_standard_config`, `weivel_standard_secrets`, `weivel_standard_paths` and
`weivel_standard_log`. The bytes are generated from the same header by `offsetof` and `sizeof`, so its copy cannot
drift from the standard's struct. The program runs on the build machine, so a cross-compiled library cannot be
described.
