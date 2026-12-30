# The wire

A session runs one host program per language, each in its own process, and a plugin in one may need a capability only
a plugin in another provides. The wire is how such a call crosses: one program serves the capability on an endpoint,
the other connects and stands a mirror of it in its own core, and every call of the mirror travels as bytes. The codec
and the frame are in `include/weivel/wire.h` and `src/wire_*.c`; the default transport is in
`include/weivel/wire_endpoint.h`, `src/wire_endpoint.c` and one `src/wire_stream_*.c` per platform. The design is
weivel's records spec `2026-12-10-calls-between-processes-design.md`, approved in revs 21 and 22, and its section 9
for every kind (revs 25, 28 and 29).

## One encoding, written by every language

The bytes do not depend on any process's layout. The codec walks the operation's description, the same one a binding
binds the definition by (see [descriptions.md](descriptions.md)), and writes each value it reaches in a fixed form:
scalars little-endian, a text or bytes as a length and its bytes, a struct as its members in order, a list, an array
or a value tree as a count and its items. So a TypeScript program writes the same bytes from its own objects as C does
from its structs, and no language reads another's memory; what holds them equal is the conformance kit's byte vectors,
`vectors/standard/wire/`, which every codec sits against the contracts of the test library
`weivel_standard_wire_probe` (`test/wire/probe.h` and `test/wire/kinds.h`).

A few things never travel because they are layout or belong to one side: a struct's leading `size` (the reader sets
its own), an answer's `storage` (the reader fills it with what it allocated, so the consumer's release frees it as any
other), and a SIZE that counts something (the count before the elements is it). A handle crosses as an id: the side
that answered it keeps a table from id to handle, the other side maps the id to whatever stands for it there, and the
codec only calls the functions the caller hands in.

The encoding is positional: a struct crosses as its members in order, with no names. So two programs exchanging calls
must describe the same revision of each contract, or each reads the other's bytes as something else.
`weivel_standard_wire_fingerprint` hashes a description's canonical form, its names, kinds and order without any offset
or size, and without `blocking` and `cancels`, which decide what the serving side does and not what the bytes mean, so
two sides that disagree on them still read each other; both sides hand the fingerprint to the handshake, which refuses programs whose contracts differ and says
so.

A call has three parts, each encoded on its own: the inputs, the answers on OK, and the refusal on REFUSED. An
operation that answers a status crosses, and so does a release of a handle, as a one-way message; a release of an
answer or of a refusal never does, because the side that called the provider copies each answer into the frame and
releases it at once.

## Definitions and descriptions cross too

Every kind crosses but a context and an answer's storage, which each side supplies for itself. A definition, handed in
as a callback or answered, crosses as an id in a table the side handing it across keeps for the connection: one byte
says whose it is, the sender's or the receiver's own, so a definition handed back reaches its owner as the very
definition it handed out and never as a stand-in of a stand-in. The sender's carries the operations it offers, a
bitmask, so the other side stands in for exactly those; a release is always offered. A description crosses in its
canonical form, its names, kinds and order without any offset or size, its `blocking` and `cancels` included, which
matter for a description the reader does not know, such as a described definition lent on again: serving it on, the
reader blocks and cancels as the sender's description says. The reader lays it out itself: a struct whose name the contract's own description gives must have the same form and takes that struct's layout, a
description defining a definition the reader knows must equal it and is that description, and any other struct is
laid out by the reader's platform's C rules. So a 32-bit program and a 64-bit one, or TypeScript and C, exchange a
definition made at run time. The result passes the description check or the part is refused. A definition described
beside a description reads that description first, whatever their order in the struct. An answer that names a
release and holds a definition crosses with the id its answering side keeps it under, which its release crosses with
in turn; an answer holding none is released at once, as any other.

How long each lives is the description's rule, the same in one process as across two
([descriptions.md](descriptions.md#how-long-a-definition-handed-in-lives)). The wire carries it by counting: every
time a definition's id crosses to a holder it counts one, and the holder ends its holdings with a RELEASE naming the
id, the call it crossed in and how many, so the side that handed it across frees its entry once its count is 0. A
holding received in a call that answers anything but OK, or whose operation borrows, ends with that answer, each side
counting the same event, and the definitions an answer held end with that answer's release. A received description
may hold at most WEIVEL_STANDARD_WIRE_DESCRIPTION_NODE_LIMIT nodes and WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT
structs in any one of its descriptions, and nest WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT deep, and a part may carry at
most WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART descriptions, since checking and laying one out costs more than its
bytes: the check compares a list's names pairwise, 0.155 s for one list of 4000 members in an MSVC Debug build.

The table a side keeps is the caller's, so the codec holds the caller to it where it can. A definition arriving is
handed to the caller, which must say what description it recorded for that id: for the receiver's own, the one it
handed across with; for a stand-in, the one it was made by. The codec refuses an answer recording none, or one whose
canonical form differs from the bytes', so no table can stand a definition in by another description. An encode
reaching a definition first walks the part naming nothing and grows the buffer to what it needs, so a refused encode
named nothing unless the caller's own function refused it.

## Bytes from another process are not trusted

Every length and count is checked against what is left of the bytes before anything is allocated, and against limits
on the frame's size, the nodes a part holds, the memory it may take and how deep it nests. A text must be well-formed
UTF-8 with no NUL, and a record may hold each key once, found by sorting its keys so a record of many entries costs no
more than it should; the encoder refuses the same things locally, with a reason, rather than send what the reader would
refuse. A decode reads the bytes
twice: once to check them and measure what they need, then once to fill exactly that, so a part cut short, a length
that lies or a count past what is left is refused before a single block is taken. A refused decode leaves the
consumer's answers as they were. The same limits bound an encode, so a cycle in a caller's memory ends at the depth
limit rather than looping.

The walk is recursive, so the depth a peer may send is the stack a reader needs. The default, 200 levels, was measured to
encode and decode within 128 KiB in an MSVC Debug build, the hungriest, so a thread with a 256 KiB stack holds the
deepest part twice over (`test/wire_stack_test.c` proves it on every build). A value tree crossing the wire is held to
those 200 levels too, below the 1000 the event bus allows inside one process, which would need about 640 KiB of stack.

## The frames between two host programs

`weivel/wire.h` defines the frame and the codec's three parts; these payloads beside them are the wire's too, so every
language's export and import write and read the same bytes. Every integer is little-endian, and a text here is a `u32`
byte length then that many bytes of UTF-8 holding no NUL, unlike the codec's TEXT, which carries a presence byte.

**The list.** Once a connection's handshake has passed, the export's first frame on it is the list of what it serves:
kind LIST, call id 0, operation 0, status OK, none of the three read by the import. Its payload is a `u32` wire version
(`WEIVEL_STANDARD_WIRE_VERSION`), a `u32` count, then each entry: the capability id, the providing plugin's import name
and its identity, three texts none of which may be empty, the `WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES` of the
fingerprint of the capability's contract, and the operations the provider offers, as a definition crossing carries
them: a `u32` count of the contract's operations and the bitmask, so a mirror offers what its provider offers. Bytes after the last entry are not read.
**A provider is its import name**, as the core knows a plugin by its import name alone: the entries naming it are every
capability that provider serves on the export, all with one identity, and the import stands one mirror for them all, as
spec section 3 has one mirror plugin per provider providing every capability of it. An export lists each provider once.
The handshake carries no fingerprint, since an import knows no contract before it has read the list. An import reads,
checks and groups a list or a list update whole before it indexes any of it, so one that fails leaves nothing behind:
it refuses a list of another version whole, ends the connection at an entry it cannot read, on one import name listed
with two identities and on one capability listed twice for a provider, and imports no entry
whose contract the libraries it loaded publish with another fingerprint, or not at all. It waits for the list at most the handshake's deadline, five seconds,
and a connection that has not listed by then is refused.

**A call.** Kind CALL, a call id the caller chooses, never 0 and never reused on that connection (a side's call ids
rise from 1), the index of the operation in the contract's description, and status OK, which is not read. Its payload
is the `u32` index of the list entry called, then the inputs part. A release of a handle is kind ONE_WAY, call id 0 and
status OK, neither read, the release's index, and the same payload, its inputs part holding the one handle. A handle
crosses as an id from a table the export keeps per connection, never 0; a release of an id the export does not hold is
ignored. **The export holds a release back while calls with its handle run**: every call read before the release that
names the handle, alone or in a struct or an array, keeps the handle until it returned, and the last of them to return
has the provider's release run, once. From the release on the id is unknown, so a call read after it is MALFORMED and
never reaches the provider. **The import holds nothing back**: it sends the release at once, while its own calls with
the handle may still be under way, since only the export knows which of them it read. A release never ends a call
with the handle, which is what `cancels` is for, and does not wait for one either, unless the call that answered the
handle lent a definition: then it returns once that definition is released, so after the last call with the handle too,
or at once from within a call that was handed it. Within one process no engine stands between, and not releasing a
handle its own call still uses is the caller's business.

A release of an answer the other side holds is a ONE_WAY whose operation is the answer's release and whose payload is
the entry index, then the `u64` id the answer crossed with, and nothing after; its operation must be the release
recorded for that id, or the connection ends.

**A call into a definition.** Kind DEFINITION_CALL, a call id as a CALL's, the index of the operation in the
definition's description, and status OK: a call of a definition the receiver handed across, lent or answered. Its
payload is the definition's `u64` id, then the inputs part read by its description; it is answered by ANSWER. A
release in such a definition is a DEFINITION_ONE_WAY, its payload the `u64` id, then what a ONE_WAY carries after
its entry index. A call naming an id the receiver no longer holds is answered REFUSED with the receiver's own refusal.

**A release of holdings.** Kind RELEASE, call id 0, operation 0 and status OK, none read. Its payload is the `u64` id
of a definition the receiver handed across, the `u64` id of the call it crossed in (the lender's for a definition
handed in, the holder's own for one answered), one byte saying which side numbered that call (1 the receiver of the
frame, 2 its sender, since both sides number their calls from 1), then a `u32` count of at least 1 of the holdings
from that call it ends, and nothing after. Another byte, or a count past what the sender holds from that call, ends
the connection.

**A list update.** Kind LIST_UPDATE, from an export after its list, call id 0, operation 0 and status OK, none read:
a `u32` count of withdrawn entry indexes, each a `u32`, then a `u32` count of added entries, each a `u32` index then
the entry as the list carries one. An index is never reused on a connection, so an added entry takes the next one; an
import ends the connection on an index it never listed, one withdrawn twice, or an added index out of order. **An update
adds and withdraws whole providers**: its added entries carry every capability of each provider they name, and an import
ends the connection on an added entry naming a provider it mirrors already and that was not withdrawn, since a mirror
plugin's capabilities are fixed once it is registered. An export withdraws every entry of a provider in one update, and
an import ends the connection on an update withdrawing only some of the entries it mirrors of one provider. Nothing is
indexed or reported for a connection that has begun ending, and a list never reopens one.

**A withdrawal answered.** Kind WITHDRAWN, from an import, call id 0, operation 0 and status OK: the `u32` index of an
entry the export withdrew, sent once the import holds nothing of that entry any more (its mirror forgotten, every
handle and held answer of it released across). The export's provider is idle only once every connection that listed
it has sent this or ended. An export ends the connection on an index it did not withdraw or one answered twice.

**An answer.** Kind ANSWER, the call's id and operation, and the operation's status, a `weivel_status`. Its payload is
the answers part on OK, the refusal part on REFUSED when the operation takes a refusal, and nothing otherwise. A call
whose inputs a side cannot decode answers MALFORMED, and one whose refusal it cannot encode REFUSED, each with nothing
in its payload. One that was carried out and whose answers it cannot encode, or cannot hand across for a bound, or that
answered NONE and found no memory to say so, answers OUTCOME_UNKNOWN, its answers released. A call a side will not make
answers REFUSED with a refusal of its own: its provider no longer provides the capability, the definition does not offer
the operation within its `size`, the definition is no longer held, or too many calls or held things are in flight. An
ANSWER always answers a call of the side reading it, since each direction of a connection carries one sender's frames,
so the two sides' call ids never meet. A side reads a status beyond the published `weivel_status` values as
OUTCOME_UNKNOWN.

**A call whose outcome cannot be known.** REFUSED says that a call was not carried out and may be made again.
OUTCOME_UNKNOWN says that it may have been: its caller asks before it repeats work that must not be done twice. A caller
is told so when the connection ends once any byte of the call was handed to the transport and before its answer was
read, when an answer cannot be read, and when an answer is past what a mirror keeps. No refusal is filled then, so an
operation without one tells the two apart as well. A call no byte of which left is REFUSED, one queued behind others
or dropped as the other side stopped reading included. What a transport took and lost cannot be told from what
arrived, so such a call counts as possibly carried out.

**What ends a connection.** A side ends a connection on a frame it cannot take: a kind it does not read, a payload
shorter than its target, an entry or an id outside what it holds, an operation outside the description or one that
does not cross, a ONE_WAY of an operation that is no release crossing, a CALL of a release, or a RELEASE counting
past what it holds. The export reads CALL, ONE_WAY, DEFINITION_CALL, DEFINITION_ONE_WAY, RELEASE, WITHDRAWN and the ANSWERs
to its stand-ins' calls; the import reads LIST, LIST_UPDATE, ANSWER, DEFINITION_CALL, DEFINITION_ONE_WAY and RELEASE,
and ignores a second list. When a connection ends, each side first fails every call still waiting on it, with
OUTCOME_UNKNOWN or REFUSED as above,
then runs once, on the same provider, the cancel its description names for each call it serves on that connection
(`cancels`, [descriptions.md](descriptions.md#what-a-dropped-connection-cancels)), with inputs copied from the running
call's, queued like any non-blocking served call, its status ignored and what it answered released; once every cancel
it queued has finished, whatever it answered, a cancel refused for want of a thread or by the host included, and at
once when it queued none, it reports CANCELS_RAN for the connection, once and before its ENDED, so a host ending a run
waits for that record and never for a time; then it waits out the calls in flight into what it handed across,
cancelled or not, then releases everything it held for the other: every
handle, every held answer through its provider's release, and every definition entry. A stand-in for the other side
stays valid memory and answers REFUSED at once from then on.

**Who reads and who writes.** A connection's reader only reads: it hands a call to a worker, a release to a queue a
worker drains, and an answer to the call waiting on it, and writes nothing. A call refused past its connection's cap is
answered by the connection's writer from a bounded queue the reader fills, and a full queue ends the connection. A call
refused within it (no thread free, its provider withdrawn, the export's cap filled by other connections) keeps its place
among the connection's served calls until its refusal is written, as an answered one does, so the refusals of a
peer keeping to its caps never fill that queue. A release and the answer to a withdrawal each give back one thing the
connection holds, so however many wait they neither end the connection nor pause its reading: two sides that paused
for what they owe each other would wait for ever. A frame no memory is left
for, an answer above all, ends the connection, so its caller hears of it rather than wait for ever; a call whose own frame finds no memory is answered OUT_OF_MEMORY
and never sent, and a binding's call holds from its start the memory its last answer needs. Every call runs
on a worker, since a call into a stand-in waits for an answer only the reader can hand over. Releases are never
refused: they are bounded by what the connection holds. A call into a stand-in has no deadline, as a mirrored call
has none. How many calls, held things, stand-ins and received descriptions a side keeps is bounded per connection and,
for what outlives one, per export; the numbers are each program's, stated in its own docs.

## The engine

`include/weivel/wire_engine.h` is everything above, written once: the handshake, the codec, the frames, the list and
its updates, each connection's tables and counts, the bounds, a connection's end, and the libffi stand-ins and
invoker, as an engine that does no I/O. A stand-in's struct and closures are made by the same code as
`weivel_standard_closures_make` ([closures](closures.md)). A host program moves the bytes with its own transport, hands them to `feed`,
and acts on the records it drains; the engine calls out only through `wake`, `submit` (the host's pool) and each
connection's non-blocking `try_write`. `submit` is told which runs are releases
(`WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_RELEASE`): a release is never refused (spec 9.3), so a pool takes one past its
ceiling and runs it on the next thread that comes free. A release a pool answers 0 for anyway waits in the engine until
another run ends or the host calls `advance`. A binding is also told which runs are
non-blocking calls `feed` read on the calling thread (`WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED`), which it may make on
that thread once the feed returned, and is asked through `waits` before a thread waits for what only a connection's
reading brings, so a thread making such a run hands its reading on first. It is reached
through the one table `weivel_standard_wire_engine_api` answers, so a process holds one engine, one libffi and one set
of tables however many languages load the standard. The staged form a binding hands it values in is
`include/weivel/wire_staged.h`, frozen apart from the wire. libffi is a pinned
sibling, `siblings/libffi`, built from source by `cmake/libffi.cmake` and linked statically with hidden visibility.

Each connection's tables follow the counting above. Both sides number their calls from 1, so a side keys a holding
by whose call it is, and a RELEASE says which side numbered its call, so a side holding the same definition from its
own call `n` and from the other side's call `n` ends exactly the one named.

The handshake inside the engine is the transport's, with the version mismatch step naming the listener's version
beside its reason, so the connecting side's refusal names both versions. The engine refuses an opening whose nonce
is all zero or equal to one of its last 64 openings', takes no frame longer than a handshake step before the peer
proved the secret, and logs at most one refusal per such connection and sixteen a second for all of them.

The C defaults of every bound are in `weivel_standard_wire_engine_bounds`: 4096 entries and 4096 stand-ins per
connection, 65536 kept answers and 16 MiB of them per stand-in, 256 received descriptions per connection and 1024 per
program, 16 blocking and 64 non-blocking calls served per connection and 64 and 256 per export or import, feed-made
frames high water 48 and bound 64, every queued frame but those giving something back high water 160 and bound 256 (both
follow the calls per connection when a host raises those alone), records high water 768 and bound 1024, 16384 stand-ins
kept until destroy, 1024 mirrors per connection and 16384 per program, sixteen log records a second per connection, and
a withdrawn provider's importers ended after 30 seconds. A served call keeps its place among the served calls until its
answer is written, so a peer that stops reading stops being served.

What ended is let go. A connection leaves the engine's list once its end completed and its last call returned, and its
memory goes with its last holder. A call the host never ran or never answered is dropped as the engine is destroyed, and
neither `submit` nor `wake` is called from there. The end of its connection never finishes then: no handle and no kept
answer of that whole connection is released, neither ENDED nor PROVIDER_IDLE comes, and a HOST provider is not told of
the handles the other side had released while the call held them. A binding that wants its handles back therefore
answers or refuses every SERVE before it destroys the engine. A stand-in whose holdings reach 0 under its contract's
rules (a borrowed definition once its call answers, any definition once the last holding is released) is retired, at
once or when the last call into it returns, and its memory stands in again for a definition of the same shape: the
contract forbids calling it after. Only a stand-in a connection's end or a withdrawal revoked stays, answering REFUSED
until destroy, since its holder may still hold the pointer until it hears revoked; those are bounded per program, which
also bounds what spec 9.7 asks per export. A mirror is freed once forgotten, and a received description once no stand-in
uses it. One copy per distinct answer kept (rev 26) is not built: a later equal answer would need what the first decode
wrote into its answers handed to the consumer member by member, which costs what the decode saves; the bounds hold an
operation polled again and again instead. A refused answer part ends its connection, since the answering side counted
what the part handed across and no frame says it was refused.

A host names a provider by the id one `provide` call answers, which carries every capability of that provider; the
export refuses a second provider of the same import name, whatever its identity, until the first is withdrawn, and
answers ENDED to a second withdrawal of one provider, the two at once included, and PROVIDER_IDLE
names the provider once every capability of it is idle. The importer reports one MIRROR record per provider, each
capability with the entry its stand-in is asked by, and a LISTED record with the number of providers once a
connection's list was read whole, an empty list included, so a host waits for that record and never for a time. A
mirror the host reports refused is forgotten at once: its stand-ins answer REFUSED without crossing. The engine's
surface is version 15, and while the engine is pre-release a binding built for any other version is served neither a
table nor an engine; version 11 gave the staged `call` the SERVE it is made within; version 12 appends
`enter_serve` and `leave_serve`, and version 13 lets `answer` take `WEIVEL_STATUS_OUTCOME_UNKNOWN` and `take` drop what
waits; version 14 appends the pump's `stop_connecting`, the outcomes NO_ENDPOINT and NOT_TRUSTED, and
the reason WHY_CLOSED, which tells the other side's end from this side's own; version 15 appends the reason WHY_VERSION,
for two sides that speak different versions of the wire, and to an ENDED record the export its connection served. A
record may grow at its end: a reader ignores what follows the fields it knows, and takes a `why` it does not know as
WHY_PROTOCOL.

A binding's own values cross in the staged form, which the engine reads and writes by the wire's own walk over the
contract, so the two forms cannot drift: they differ only in a NULL TEXT, TEXTS or BYTES (the length `0xFFFFFFFF` in
place of a presence byte), a handle, definition or description staged as an engine-wide reference, and a held answer's
id, which the staged form leaves out. Since wire version 3 both forms carry a TEXTS' and a BYTES' presence, so NULL
and empty differ across as they do in one process, and an empty one arrives as a pointer that is not NULL.
`weivel_standard_wire_stage` and `weivel_standard_wire_unstage` (`weivel/wire.h`) turn one part's wire bytes into its
staged bytes and back, through the same walk, so a binding tests its own staged writer against the wire and the kit
pairs the two forms in its vectors. A reference names what the binding adopted (`adopt`, a handle with its
token and type, the same reference for the same token while it is held), a handle or a description it was handed (a
description copied, valid until it is released), or the stand-in of a mirror's capability or a received definition.
`call` calls a mirror's capability or a received definition with staged inputs and `invoke` a C definition of a contract
handed in, on the pool; each answers in an ANSWERED record. A `call` a SERVE's handler makes names that SERVE's call
as `within`, so it carries the cause of the call it is nested in (spec 10.7), as a C definition's call into a stand-in
inside `run` does: a marked loop waiting in C on a peer whose provider calls it back then has that call back refused at
once rather than queued for the waiting loop. A call the binding starts on its own, or after the SERVE was answered,
names none and carries the calling thread's cause or a fresh one. A handler that calls C synchronously brackets that call
with `enter_serve`, naming its SERVE's call as `within` does, and `leave_serve`, so the C code's calls into stand-ins
carry the same cause. The driver brackets every `serve` it runs this way, so a HOST or HOST_NATIVE provider served
through it carries its SERVE's cause into every stand-in call `serve` makes on its own thread. A HOST provider's calls reach the binding as SERVE records
with staged inputs, answered with `answer`, each naming the provider's token, the index of the capability called in the
provider's list (0 for a provider of one capability and for an adopted definition) and that capability's operation, so
one provider of several capabilities routes each call; HOST_NATIVE's carry the call's arguments in C memory instead, one
pointer per parameter after the context, as libffi passes them, the binding writing each answer where its pointer
points. What a HOST_NATIVE provider answered goes back to it in RELEASE records naming the answer's pointer; an adopted
handle a HOST provider answered stays held until the peer releases it, when a RELEASE record names its token and a
LET_GO record lets the binding drop it. A RELEASE names the provider's token, the connection whose holding it ends and
the index of the capability whose release it runs, as a SERVE does, since two capabilities of one provider may answer
the same handle number. The connection is never 0: every RELEASE comes of a call served over a connection (its answer
failing to cross, released by the peer, or ended with the connection) and is queued before that connection's ENDED. A
LET_GO needs no capability, since the reference and generation it names are the engine's own, unique in the engine.
A call into a HOST provider nested in the call a marked thread waits on is refused at once, since only that thread
could serve it.

A binding lends a definition of its own by adopting it with its description, offered mask and token: the engine lends
it under an entry like any C definition, and serves each call into it from across as a SERVE record naming that
token, as a HOST provider's. Released, its adoption is let go at once and a call into it from then on is refused. An
ANSWERED record carries a reference for each held answer before the staged answers, which `release` releases across
through the release the peer expects; `release` of a received definition ends what calls into it answered. `release`
of a handle never waits for calls into what its call lent, which run in the binding's own language: the SERVE records
still queued for those definitions are dropped and their calls refused, and a call into them is refused while the
other side still holds them for that call.

What this version does not serve yet: an operation that answers a held answer beside another answer reaching a
definition, which is refused when its contract is handed in, since the codec's handles cannot tell which of the two a
definition belongs to.

`include/weivel/wire_pump.h` is the standard's pump of the engine over the default transport: a connection's reading
threads and its writer thread, and an accepting thread per listen, and nothing else. A host that drains records
itself, as a TypeScript event loop does (spec 10.6), uses it alone: it hands the pump each CONNECTED and ENDED record
it drained, runs every run the pump hands its `submit`, and keeps the engine's time. `include/weivel/wire_pool.h` is
the standard's pool, also usable alone: each job handed to it gets a thread at once, an idle one or a new one below its
ceiling, each with a 1 MiB stack, and past the ceiling a job is refused but for a release, which waits for the pool's
release worker or the next thread that comes free; a job is the host's own structure, so the pool knows nothing of the
engine, and a host's `submit` hands it a job per run that calls the engine's `run`. `include/weivel/wire_driver.h` is
the standard's driver of the engine for a C host program: the pump and the pool, and on top of them a drain thread
calling the host's callbacks for the records a C host acts on, a release thread and a timer thread advancing the
engine's time; no thread's logic exists twice. The drain reads records into a
64 KiB area; a record longer than that (a SERVE carrying large staged inputs) grows the area to the length the engine
reports, never past the frame limit, which no record can pass: a SERVE's or an ANSWERED record's staged part is written
into a buffer reserved under that limit, and a MIRROR record is shorter than the list frame it came from. While there
is no memory for the room, the record stays at the head of the queue and the drain tries again each tick, so nothing
behind it is skipped. The pump's `try_write` writes what the transport takes without waiting (a socket's
non-blocking send, or no more than a pipe's free room), so a frame is written by the thread that made it while the
connection is idle and reaches the writer thread only once a write would wait. The engine tells the pump so, and that
a paused reading may read again, on the connection itself (the opening's `signal`, engine version 10) in place of
OUTGOING and RESUME records, so no record a host has yet to drain holds a connection's writing or reading up: a drain
thread waiting on a call's answer (spec 10.7) still has the call written and its answer read. A reader
reads what has arrived and feeds it whole, so frames that arrived together cost one read. A
non-blocking call into a C definition the engine serves is made by the thread that read it, once its feed returned,
and its answer written by that thread, so a round trip costs the transport's wakes and the engine's own work; blocking
calls, releases, cancels and every HOST or HOST_NATIVE SERVE keep the pool. Before such a call waits for what only its
connection's reading brings (a stand-in call's answer, a release's lent calls), or when the connection is interrupted
under it, the thread lets go of its reading, which another reading thread of the same connection takes up (one
started when none is idle, never a pool thread, all joined when the connection closes), and hands the calls its feed
read after that one to the pool, so none waits behind it. Only with no reading thread to be had (no memory or thread,
or the connection closing) is the stand-in call refused unsent, and a release then returns without that wait, logged.
Whether a connection's reading is paused is read from the engine after every RESUME, and an interrupt wakes a paused
reading too, which then ends the connection rather than wait for a resume. A write that finds the other side gone
interrupts nothing while something that side sent is left to read, so an answer that arrived is told as it was given;
what the engine still holds to write is let go, and once nothing is left to read the connection ends, whether the other
side closed or stayed without receiving. Each `try_write` counts as a
run in flight, so ENDED never comes while one is still running. The thread holding a connection's reading, once reading ends
(the peer left, the engine refused a frame, or the host or the pump interrupted it), joins the writer and closes the
transport, giving its place in the listener's census back, before it tells the engine; so the other side hears the
end at once while this side's engine still waits out the calls in flight before ENDED, nothing uses the transport
after that close, and the reader is joined once ENDED comes. An end the engine starts on its own (a deadline `advance`
reaches, a withdrawal's among them, or a host calling the engine's `end` directly) signals OUTGOING (queues an
OUTGOING record for a binding that gave no `signal`), and `take` answers ENDED from then on: a binding whose `take`
answers ENDED ends its transport at once, as the pump's writer does by interrupting it, which wakes the reader into the close above. The driver tells the host each connection that
passed its handshake, an accepted one with the export it serves, and forwards each LISTED record, so a host ends its
export's connections itself with `weivel_standard_wire_driver_end` rather than waiting for a withdrawal's deadline;
`weivel_standard_wire_driver_accepted` lists every connection the driver accepted for an export and has not heard end,
one whose CONNECTED record the drain has not handed on yet included, so a run's end ends every one. The
driver hands a MIRROR record's names over whole, whatever their length; a record it cannot read whole or make room for
is logged and the mirror reported REFUSED, never skipped. A host serving its own providers HOST or HOST_NATIVE, as a
Rust host does, gives the driver `serve`, `release` and `let_go`. Each SERVE reaches `serve`, with the index of the
capability called, on a pool thread of its own, never on the drain thread, so a blocking provider holds no record behind
it; a `serve` blocked on something only a later SERVE can provide waits on the pool's ceiling, since past it that later
SERVE is refused. A SERVE's staged inputs are copied out of the drain's record area for the length of `serve`, and the
references they carry are the host's to release; its native arguments are the engine's until the call is answered, which
the engine waits for even past the connection's end before it reports ENDED. A SERVE the host has no `serve` for, or no
thread or memory for, is answered REFUSED with the engine's own refusal naming why, and the references its inputs
carried are undone; a record past the frame limit, which no record can be, is taken out of the queue, a SERVE answered
REFUSED. The release thread takes RELEASE, LET_GO, PROVIDER_IDLE, CANCELS_RAN and ENDED as the engine queued them, each kept in a
slot made with the driver, or past the slots in memory of its own, until the host's callback for it returned, so a
release once drained is never dropped for want of memory. It never blocks: it hands each RELEASE to `release` on a
pool thread at once, since a provider's release may block (spec 9.5), and runs each other record itself once every
record queued before it that it waits for returned; a record never waits for one queued after it. A LET_GO of a token
waits for every earlier release of that value and every earlier release by a provider of that token, since two
providers may release one value and an adopted definition is served as a provider whose token is its own, and is tied
to the provider and connection of each, however many; a PROVIDER_IDLE waits for its provider's earlier releases and the
earlier LET_GOs tied to it, an ENDED for its connection's earlier releases and the earlier LET_GOs tied to it, and a
CANCELS_RAN, which reaches `cancels_ran`, for nothing, so a host hears it before its connection's ENDED. So a
drop never comes before or during a release that may use its object, and a plugin is deactivated, or a connection
reported ended, only after its releases; the records of other providers and connections keep flowing past a release
that blocks, one provider's releases run alongside each other, and no stream of later releases of a value, provider or
connection holds back a record queued before them. The lane lists its unfinished records per value, provider and
connection in the order they were queued; a waiting record is parked on the newest one queued before it and handed to
the next older one as that one returns, so every wait follows records queued earlier, each record is reached in the
end, and taking one never rescans the lane. The lane holds every record the drain hands it, bounded per connection by
the holdings one side hands across (spec 9.7), so the drain never waits on it; a record the lane has no memory for is
tried again each tick, the records behind it waiting in their order, while every connection's writer and reader still
hear from the engine without a record, so a host's `release` waiting for a stand-in call's answer is never held up by
the lane. Past the pool's ceiling a
release, the host's or one the engine flags, waits for the pool's release worker, one thread beyond the ceiling that
runs only releases, or for the next pool thread that comes free, so a release never waits behind calls blocked on
something only a release frees. Only a host release handed on after the pool stopped, during destroy's last drain,
runs on the release thread itself, marked as the engine's. `let_go`, `provider_idle` and `ended` must not block; the
release thread is marked as the engine's (`mark_thread`), so a handle one of them releases through a stand-in is
released without waiting for the peer to release what its call lent, and a stand-in call one makes anyway waits as a
marked thread does (spec 10.7): a call from one into this program's own HOST provider is refused as such a wait, and
a release on that thread does not wait for calls still running into ENGINE-served definitions lent with the handle.
`destroy` ends the connections, then waits until the pool, the drain and the release thread are all quiet at once, a
record held back or a release running on the pool counted until its callback returned, since each can give the
others work, and only then stops them, so every release an ending causes, and every record held back behind one,
still reaches its provider or the host.
`test/fuzz/wire_engine_feed_fuzz.c` is a libFuzzer harness for the engine's
feed path and `test/fuzz/wire_staged_fuzz.c` one for the staged form's decode, both built with
`-DWEIVEL_STANDARD_FUZZ=ON` under clang.

## The transport

The default transport is a Unix domain socket on Linux and macOS and a named pipe on Windows, carrying whole frames in
order. A host may replace it with anything that does the same; nothing in the codec knows which transport carried the
bytes.

Only the user who made an endpoint can reach it. On POSIX the socket lives in a directory of that user's that nobody
else may enter, since some systems ignore a socket's own mode; the directories above it are the provider's to choose.
The socket is made with mode 0600 before it listens, and each side asks the kernel who the other side is and refuses
another user. The endpoint's directory must be on a local file system: locks over NFS or SMB are not supported.

A listener holds an exclusive lock on a file beside its socket, `<endpoint>.lock`, for its whole life; the system
releases it when the listener's process dies. The lock file must be a regular file of the user's alone, mode 0600, with
one name, and is never followed through a link; where the system lets a user set it (Linux), the file carries the
sticky bit, so the XDG runtime directory's cleanup leaves it in place. A listen takes that lock without waiting before
it binds: when a listener that is alive holds it, the listen is refused at once; when it is taken, a socket of this
user's at the path was left by a listener that died, or by one from before the lock, and is replaced, even when that
older listener is still alive; anything else there is refused. Whether a listener lives is never judged by connecting
to it, since macOS refuses a connection to a full backlog just as it does to a dead socket.

A listener unlinks its socket, then its lock file, then lets the lock go, and a listen counts a lock only while the file
it locked is still the one at the path, so the endpoint has one holder as long as nothing outside the listeners removes
or replaces the lock file. If something does (a cleanup job, or a process of the user renaming over it), a second
listen takes a lock on the new file and replaces the first listener's socket while that listener lives; the first one,
on closing, sees that its lock is no longer on the file at the path and leaves the second's socket and lock file alone.

The lock and the listening socket are inherited across fork, so they are let go only when every process that holds
them has exited or run another program (both are close-on-exec); until then a listen at the endpoint is refused. On
Windows the pipe is
created as the name's first instance, owned by the user; the listener makes all its instances at once, then keeps a
security descriptor granting reading and writing alone, to the user and, through OWNER RIGHTS, to the owner, so no
process, of this user or another, can make an instance of its own beside them or change that once it is narrowed. A
process of the same user can still slip an instance in while the listener is making its own, so the listener then
counts the pipe's instances, and refuses the listen when there are more than it made. Remote clients are
refused, and the connecting side refuses a pipe another user owns.

Neither side sends the secret. The connecting side sends a nonce; the listener answers its own nonce and an HMAC-SHA256
of a label, the wire version, the contracts' fingerprint and both nonces under the secret; the connecting side checks
it before it sends anything else, then answers its own HMAC under another label, which the listener checks before it
welcomes the connection. So a process of the same user that stood at the endpoint in the listener's place learns
nothing it could use and is refused, and one that connects without the secret calls nothing. What this does not stop
is a process of the same user that already holds a connection to the listener relaying a handshake through it and then
reading the calls it relays, since frames are not encrypted; a process of the same user can read either program's
memory anyway. The secret is 32 to 256 bytes the provider takes from the operating system's random source for each
session, and the endpoint's name should be random per session too; both are the provider's, from its plan (see
[services.md](services.md#host-what-a-program-runs)), as weivel names no file, pipe or socket of its own.

Accepting hands a connection out as soon as the kernel vouches for its user, and the handshake then runs on it, on any
thread, within a deadline of five seconds unless the session names another. A program runs each handshake on a thread of
its own, so a silent or slow peer never holds up the next one. A peer that runs past the deadline is REFUSED, one that
leaves during its handshake is BROKEN and one that proves nothing is NOT_TRUSTED, none of them read as the end of the
listener's own stream. A listener holds at most 8 connections whose handshake has not ended and 32 in all, and refuses
the next. Connecting waits at most that deadline for the listener to take the connection, then runs its side of the
handshake within a deadline of its own. A listener that is alive and stays busy to the deadline, its queue full or every
instance of its pipe taken, is REFUSED on every system, and an endpoint nobody listens at is NO_ENDPOINT at once: where
macOS refuses both alike, the listener's lock tells them apart, and where Windows calls both busy, since a connection a
closed listener had accepted is still open, the pipe's instances do: a Windows listener keeps at least 32 instances for
as long as it lives. A connecting program counts on that number, so it may grow, never fall. A host that stops calls
`weivel_standard_wire_driver_stop_connecting`, or the pump's `stop_connecting`: a connect that waits gives up within 50
milliseconds, and every later one answers ENDED at once. Another user at the endpoint is NOT_TRUSTED, to a listen as to
a connect. Windows lets a pipe's user be read only through a connection, so a listen that finds its endpoint taken
makes one that leaves at once, and a pipe with every instance taken is NO_ENDPOINT, whoever's it is; one that does not
even let this user read whose it is counts as another's, since a listener of this user's always does. A listener that
holds all the connections it takes hangs up on the next, on Windows at times before its user could be read: the connect
then tries again every 10 milliseconds, and is REFUSED at the deadline as at a busy pipe, or NO_ENDPOINT once the
listener is gone. Where its user was read first, the connect succeeds and the connection ends a moment later as closed
by the other side, so a connect that answered DONE says nothing yet about a provider.

One connection carries many calls at once, told apart by their call ids, so it is read by one thread and written by any
number: each frame is written whole under the connection's lock. A read or an accept blocked on a connection can be
ended from another thread, which is how a program shuts a connection down, and the other side then sees the end of the
stream once it has read what was written, as a POSIX shutdown gives it: on Windows a listener's instance is disconnected
at the interrupt, on the system's thread pool after the same wait for the other side to read described below, and
handed back only at the close, so no disconnect reaches an instance another client took. A connecting side on Windows
has no such half close, so the listener hears its end at its close, which the standard's driver makes as soon as
reading ends. A connection and a listener are counted, so
each thread that uses one holds a reference and an interrupt can race a close without touching anything freed. On Windows a listener reuses each pipe instance for the next client, and handing one back discards
whatever the other side has not read yet, so a closed instance is handed back on the system's thread pool once the
other side has read everything or left, or after five seconds; the close itself never waits. Windows counts a read
still waiting on the other side against what the listener's side may write, as though that many bytes were unread, so
the standard's reader waits for bytes with a read of none and only then reads them, and an ended connection's
instance is handed back as soon as the reader has read what was written; a program reading the pipe handle with its
own threads does the same, or each close of its connection waits out the five seconds. A write
has no deadline: a peer that stops reading makes its writer wait, so a program never answers a call on the thread that
reads the connection. The other side closing is read as the end
of the stream, after which the import side fails every call still waiting.
