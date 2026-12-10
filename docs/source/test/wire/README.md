What the wire's tests share: a contract reaching every kind the wire carries, contracts each reaching one kind it refuses, samples and deep comparisons. The contracts are described by `weivel-describe` at build time into a shared test library, `weivel_standard_wire_probe`, which exports nothing but their descriptions, so the conformance kit and a language implementing its own codec load the very contracts the standard's tests encode against; nothing implements them, and nothing links the library into the standard. The wire's byte vectors live in the conformance kit, under `vectors/standard/wire/`, and the standard's drift job sits them (see [the wire doc](../../../wire.md)).

<!-- generated: source-children -->
- [darwin_sockets.c](../../../../test/wire/darwin_sockets.c) - Linux only: `recv` and `connect` wrapped to behave as macOS's do, so a lost wakeup or a refused full backlog shows on Linux
- [endpoints.c](../../../../test/wire/endpoints.c) - fresh endpoints, sessions, listening, and a raw connection that speaks no handshake
- [endpoints.h](../../../../test/wire/endpoints.h) - the transport tests' shared helpers
- [export.h](../../../../test/wire/export.h) - the export macro of the shared library answering the contracts' descriptions
- [probe.h](../../../../test/wire/probe.h) - a contract reaching every kind the wire carries
- [refused.h](../../../../test/wire/refused.h) - contracts each reaching one kind the wire refuses
- [samples.c](../../../../test/wire/samples.c) - a sample in every member kind, outlines, deep comparisons and handles crossing as their address
- [samples.h](../../../../test/wire/samples.h) - the shared samples' declarations and the probe's operations by name
<!-- end generated -->
