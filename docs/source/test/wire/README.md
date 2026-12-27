What the wire's tests share: a contract reaching every kind of bytes the wire carries, contracts carrying definitions handed in, answered, held in an answer and described beside a description, samples and deep comparisons. The contracts are described by `weivel-describe` at build time into a shared test library, `weivel_standard_wire_probe`, which exports nothing but their descriptions and their text, declared in `library.json`, so the conformance kit and a language implementing its own codec load the very contracts the standard's tests encode against; nothing implements them, and nothing links the library into the standard. The wire's byte vectors live in the conformance kit, under `vectors/standard/wire/`, and the standard's drift job sits them (see [the wire doc](../../../wire.md)).

<!-- generated: source-children -->
- [darwin_sockets.c](../../../../test/wire/darwin_sockets.c) - Linux only: `recv`, `send`, `connect`, `getsockopt` and `fcntl` wrapped to behave as macOS's do, so a lost wakeup, a send that sleeps, a refused full backlog, a side that hung up and whose user is not told or a lock both kinds of call see shows on Linux
- [endpoints.c](../../../../test/wire/endpoints.c) - fresh endpoints, sessions, listening, and a raw connection that speaks no handshake
- [endpoints.h](../../../../test/wire/endpoints.h) - the transport tests' shared helpers
- [engine_couple.c](../../../../test/wire/engine_couple.c) - two engines joined on one thread, a call's steps in one known order
- [engine_couple.h](../../../../test/wire/engine_couple.h) - the couple's functions
- [engine_pair.c](../../../../test/wire/engine_pair.c) - two engines in one process over an in-memory pair of connections
- [engine_pair.h](../../../../test/wire/engine_pair.h) - the pair's functions
- [export.h](../../../../test/wire/export.h) - the export macro of the shared library answering the contracts' descriptions
- [filled_listener.c](../../../../test/wire/filled_listener.c) - a listener that accepts nothing, filled until the next connection finds it busy
- [filled_listener.h](../../../../test/wire/filled_listener.h) - the filled listener's functions
- [kinds.h](../../../../test/wire/kinds.h) - contracts carrying a definition handed in, one lent for the call alone, one answered, an answer holding one, a definition described beside its description in either order, and one whose calls a drop cancels in both forms of `@cancels`
- [probe.h](../../../../test/wire/probe.h) - a contract reaching every kind the wire carries
- [releasing.h](../../../../test/wire/releasing.h) - a contract whose answers keep their storage in a struct without a size, beside a definition, and beside a text no release frees
- [samples.c](../../../../test/wire/samples.c) - a sample in every member kind, outlines, deep comparisons and handles crossing as their address
- [samples.h](../../../../test/wire/samples.h) - the shared samples' declarations and the probe's operations by name
- [spools.h](../../../../test/wire/spools.h) - a contract whose blocking operations take a handle alone, in a struct, in an array of structs and beside a definition
<!-- end generated -->
