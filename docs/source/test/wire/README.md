What the wire's tests share: a contract reaching every kind the wire carries, contracts each reaching one kind it refuses, samples and deep comparisons. The contracts are described by `weivel-describe` at build time into a shared test library, `weivel_standard_wire_probe`, which exports nothing but their descriptions, so the conformance kit and a language implementing its own codec load the very contracts the standard's tests encode against; nothing implements them, and nothing links the library into the standard. `vectors/` holds the wire's byte vectors, one per file in the conformance kit's shape so the kit can take them whole: `wire.encode` gives a value and the bytes it encodes to, which `wire_vectors_test.c` also decodes and encodes again; `wire.decode` gives bytes and the path a decoder refuses them at; `wire.contract` gives a contract and the path it is refused at (see [the wire doc](../../../wire.md)).

<!-- generated: source-children -->
- [endpoints.c](../../../../test/wire/endpoints.c) - fresh endpoints, sessions, listening, and a raw connection that speaks no handshake
- [endpoints.h](../../../../test/wire/endpoints.h) - the transport tests' shared helpers
- [export.h](../../../../test/wire/export.h) - the export macro of the shared library answering the contracts' descriptions
- [probe.h](../../../../test/wire/probe.h) - a contract reaching every kind the wire carries
- [refused.h](../../../../test/wire/refused.h) - contracts each reaching one kind the wire refuses
- [samples.c](../../../../test/wire/samples.c) - a sample in every member kind, outlines, deep comparisons and handles crossing as their address
- [samples.h](../../../../test/wire/samples.h) - the shared samples' declarations and the probe's operations by name
<!-- end generated -->
