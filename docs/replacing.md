# Replacing the standard

The standard is the shared C layer every weivel language implementation links: one manifest reader, one set of service
ids and layouts, one description check, one wire engine. That is what keeps the languages consistent. Each part of it
is a default that a host or a language may replace on its own; replacing the standard whole is allowed and not
recommended. This doc says what each replacement means and what it still owes.

## What the core knows

Nothing of the standard. The core takes a manifest as a C structure and a clock as a number, and reads no file,
environment variable or format. The dependency runs one way: the standard links the core (at the commit `repo.json`
pins) for the manifest structure, the status codes and the string list type, and the core holds no reference back.

## What may be replaced

- **A manifest format or a layout.** A host that wants another format, another layout or no files at all builds the
  core's structures itself. The core accepts what it is given.
- **A service's provider.** A host serves its own provider under the service's id. The definitions in `services.h`,
  `scope.h` and `host.h` are the contract: a provider fills the struct of function pointers the header publishes and
  serves it, and a consumer calls through it and cannot tell whose it is. The standard ships no provider of them, only
  the ids and the structs, so every provider is a replacement in this sense.
- **The transport and the driver's threads.** A host may carry the wire over another transport ([wire.md](wire.md)), or
  drive the engine with threads of its own instead of the driver's.
- **The whole standard.** A language implementation may be written without it, translating the same definitions from
  the headers. It then owns everything listed here, and keeping it consistent with the other languages is its own work.

## What a replacement owes

- **The ids and layouts stay as published.** A service id is a promise to every plugin that resolves it, and a
  definition's layout is the promise to every language that translated it. Fields and operations are only appended,
  and a published code, kind, level or mode keeps its number.
- **A manifest format is its own world.** Plugins written for the JSON manifest load where the JSON manifest is read.
  A replacement that reads another format produces the core's manifest structure and owes the core nothing else; it
  does not owe the schema, which is the JSON format's.
- **The wire engine's bytes are the wire.** A program that replaces the engine speaks another wire, and no program on
  the standard's engine can call it.
- **Behaviour the standard holds is held by vectors, not by this repository.** The standard's behaviour is judged by
  the conformance kit's vectors (the conformance kit's `docs/vectors/`), which this repository
  does not own, so a replacement can be judged by the same ones where it claims the same behaviour.
