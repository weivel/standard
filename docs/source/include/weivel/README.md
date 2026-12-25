The public headers, each one a part of the standard: the declarations, and in their comments the contract of every call, which is where a language implementation reads its behaviour. The conventions every header follows (sized structs that only grow, refusals as data, who frees what) are [the conventions doc](../../../conventions.md)'s, the manifest and its validation are [the manifests doc](../../../manifests.md)'s, and each service's meaning is in [the services doc](../../../services.md). `standard_api.h` is the one place the export macro is decided, so the static, shared and consumer builds differ in nothing else.

<!-- generated: source-children -->
- [calls.h](../../../../include/weivel/calls.h) - calling any operation of a definition laid out by a description, handed the native arguments
- [closures.h](../../../../include/weivel/closures.h) - a C definition made at run time from its description, every operation a closure calling one callback
- [contracts.h](../../../../include/weivel/contracts.h) - the text a library carries its contracts in, its form and how it grows, and the counted set read from it
- [description.h](../../../../include/weivel/description.h) - the description types, their kinds, roles and forms, and the check every binding runs first
- [descriptions.h](../../../../include/weivel/descriptions.h) - the descriptions of the standard's definitions other definitions nest, and how a library serving one describes it
- [event_bus.h](../../../../include/weivel/event_bus.h) - the event bus a host program runs: making each plugin's events, closing them and delivering on the program's thread
- [events.h](../../../../include/weivel/events.h) - the events service: a plugin's publish and subscribe, the event a listener hears and the listener it hands in
- [host.h](../../../../include/weivel/host.h) - the host service: the plan a run follows, the outcome of each plugin, when to tick, and the order the program follows
- [identity.h](../../../../include/weivel/identity.h) - a repository identity taken apart, parsed and compared
- [json.h](../../../../include/weivel/json.h) - the JSON reader and its tree, with what it refuses beyond the grammar
- [layout.h](../../../../include/weivel/layout.h) - discovery: the plugins and failures one scan of a directory answers
- [library.h](../../../../include/weivel/library.h) - the library declaration: services, functions, their kinds and the contracts it publishes
- [mirrors.h](../../../../include/weivel/mirrors.h) - the mirror list, expanding a template for a hash
- [scope.h](../../../../include/weivel/scope.h) - the scope service: one plugin's own config, secrets, paths and log, and further services of the provider's own
- [services.h](../../../../include/weivel/services.h) - the config, secrets, paths and log definitions, the service refusal and the conventions of every definition
- [sha256.h](../../../../include/weivel/sha256.h) - SHA-256, and the check that a download is the file that was asked for
- [standard.h](../../../../include/weivel/standard.h) - the refusal, the manifest read and its validation, the conventions every declaration follows
- [standard_api.h](../../../../include/weivel/standard_api.h) - the export macro, decided once for static, shared and consuming builds
- [value.h](../../../../include/weivel/value.h) - the typed value tree a definition hands data in
- [wire.h](../../../../include/weivel/wire.h) - the wire: the frame, the codec that encodes and decodes one part of a described call, its limits and the handles it maps
- [wire_driver.h](../../../../include/weivel/wire_driver.h) - the blocking driver of the wire engine for a C host program, so a C program writes no wire code of its own
- [wire_endpoint.h](../../../../include/weivel/wire_endpoint.h) - the default transport: listening, accepting, connecting, reading and writing frames, and who may connect
- [wire_engine.h](../../../../include/weivel/wire_engine.h) - the wire engine: everything that defines or decides calls between two host processes, written once for every language
- [wire_pool.h](../../../../include/weivel/wire_pool.h) - the pool: a thread at once for every job up to a ceiling, and a release worker so a release is never refused
- [wire_pump.h](../../../../include/weivel/wire_pump.h) - the pump of the wire engine: each connection's reading and writing threads, for a host that drains records itself
- [wire_staged.h](../../../../include/weivel/wire_staged.h) - the staged form a binding hands the engine its values in, frozen independently of the wire
<!-- end generated -->
