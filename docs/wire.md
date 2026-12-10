# The wire

A session runs one host program per language, each in its own process, and a plugin in one may need a capability only
a plugin in another provides. The wire is how such a call crosses: one program serves the capability on an endpoint,
the other connects and stands a mirror of it in its own core, and every call of the mirror travels as bytes. The codec
and the frame are in `include/weivel/wire.h` and `src/wire_*.c`; the default transport is in
`include/weivel/wire_endpoint.h`, `src/wire_endpoint.c` and one `src/wire_stream_*.c` per platform. The design is
weivel's records spec `2026-12-10-calls-between-processes-design.md`, approved in revs 21 and 22.

## One encoding, written by every language

The bytes do not depend on any process's layout. The codec walks the operation's description, the same one a binding
binds the definition by (see [descriptions.md](descriptions.md)), and writes each value it reaches in a fixed form:
scalars little-endian, a text or bytes as a length and its bytes, a struct as its members in order, a list, an array
or a value tree as a count and its items. So a TypeScript program writes the same bytes from its own objects as C does
from its structs, and no language reads another's memory; what holds them equal is the conformance kit's byte vectors,
`vectors/standard/wire/`, which every codec sits against the contracts of the test library
`weivel_standard_wire_probe` (`test/wire/probe.h` and `test/wire/refused.h`).

A few things never travel because they are layout or belong to one side: a struct's leading `size` (the reader sets
its own), an answer's `storage` (the reader fills it with what it allocated, so the consumer's release frees it as any
other), and a SIZE that counts something (the count before the elements is it). A handle crosses as an id: the side
that answered it keeps a table from id to handle, the other side maps the id to whatever stands for it there, and the
codec only calls the two functions the caller hands in.

The encoding is positional: a struct crosses as its members in order, with no names. So two programs exchanging calls
must describe the same revision of each contract, or each reads the other's bytes as something else.
`weivel_standard_wire_fingerprint` hashes a description's canonical form, its names, kinds and order without any offset
or size, and both sides hand the fingerprint to the handshake, which refuses programs whose contracts differ and says
so.

A call has three parts, each encoded on its own: the inputs, the answers on OK, and the refusal on REFUSED. An
operation that answers a status crosses, and so does a release of a handle, as a one-way message; a release of an
answer or of a refusal never does, because the side that called the provider copies each answer into the frame and
releases it at once.

## What does not cross yet

A context never crosses, since each side has its own. A definition handed in or answered, a description and a
definition described beside one cannot cross in this version: a callback across processes needs the far side to call
back, which is a later slice. A contract is checked once, when it is made ready to cross, and one that reaches any of
these from an operation that crosses is refused whole, naming the operation and the member, so a capability either
crosses entirely or is not exported at all.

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
and its identity, three texts none of which may be empty, and the `WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES` of the
fingerprint of the capability's contract. Bytes after the last entry are not read. The handshake carries no
fingerprint, since an import knows no contract before it has read the list. An import refuses a list of another
version whole, stops at the first entry it cannot read, and imports no entry whose contract the libraries it loaded
publish with another fingerprint, or not at all. It waits for the list at most the handshake's deadline, five seconds,
and a connection that has not listed by then is refused.

**A call.** Kind CALL, a call id the caller chooses, never 0 and unique among its calls in flight on that connection,
the index of the operation in the contract's description, and status OK, which is not read. Its payload is the `u32`
index of the list entry called, then the inputs part. A release of a handle is kind ONE_WAY, call id 0 and status OK,
neither read, the release's index, and the same payload, its inputs part holding the one handle. A handle crosses as an
id from a table the export keeps per connection, never 0; a release of an id the export does not hold is ignored.

**An answer.** Kind ANSWER, the call's id and operation, and the operation's status, a `weivel_status`. Its payload is
the answers part on OK, the refusal part on REFUSED when the operation takes a refusal, and nothing otherwise. A call
whose inputs the export cannot decode answers MALFORMED, and so does one whose answers it cannot encode, each with
nothing in its payload. A call the export will not make answers REFUSED with a refusal of the export's own: its provider
no longer provides the capability, the provider's definition does not offer the operation within its `size`, or too
many blocking calls are in flight. An import reads a status beyond the published `weivel_status` values as REFUSED.

**What ends a connection.** The export ends a connection on a frame it cannot take: a kind other than CALL or ONE_WAY,
a payload shorter than the entry index, an entry outside its list, an operation outside the description or one that
does not cross, a ONE_WAY of an operation that is no release of a handle, or a CALL of a release. When a connection
ends, the export releases every handle it holds for it, a handle a call in flight reads once that call returns, and the
import fails every call still waiting on it. The import ignores frames other than LIST and ANSWER, and a second list.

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
thread, within a deadline of five seconds unless the session names another. A program runs each handshake on a thread
of its own, so a silent or slow peer never holds up the next one. A peer that leaves during its handshake, or runs past the deadline, is refused, never read as the end of
the listener's own stream. A listener holds at most 8 connections whose handshake has not ended and 32 in all, and
refuses the next. Connecting waits at most that deadline for the listener to take the connection, a full queue
or busy pipe included, then runs its side of the handshake within a deadline of its own.

One connection carries many calls at once, told apart by their call ids, so it is read by one thread and written by any
number: each frame is written whole under the connection's lock. A read or an accept blocked on a connection can be
ended from another thread, which is how a program shuts a connection down; a connection and a listener are counted, so
each thread that uses one holds a reference and an interrupt can race a close without touching anything freed. On Windows a listener reuses each pipe instance for the next client, and handing one back discards
whatever the other side has not read yet, so a closed instance is handed back on the system's thread pool once the
other side has read everything or left, or after five seconds; the close itself never waits. A write
has no deadline: a peer that stops reading makes its writer wait, so a program never answers a call on the thread that
reads the connection. The other side closing is read as the end
of the stream, after which the import side fails every call still waiting.
