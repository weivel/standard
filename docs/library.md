# The library declaration

A C library that plugins call declares itself in a JSON file, and `weivel_standard_read_library` reads and checks it.
The struct and its parts are in `include/weivel/library.h`; the code is `src/library.c`.

## What it declares

A declaration names the library by the `importName` plugins import it by, its version, and what it offers, so all of it
can be read without running the library. It must declare something, a service or a contract. Three lists hold the
contracts, each saying where a table comes from:

- `services`: what the library offers itself, each with an `id`. A service of one table states `"kind": "definition"` and
  nothing more, since the library's text names the function answering the table and describes it. A service of bytes
  functions lists them under `functions`.
- `contracts`: what plugins implement, each with a `capability`. The library publishes the shape and serves no table.
- `madeAtRunTime`: contracts whose tables are made for each plugin while a host runs, as `weivel.events`' are, each with
  an `id`. A host compares them with the text and offers them to nobody, since whoever opens a plugin's scope does.

`describedBy` names the exported function answering [the text](contracts.md) of the library's contracts. It is required as
soon as a service states its kind or a contract is listed, and refused in a library of bytes functions alone, which has
nothing to describe. The lists and the text say the same: a host refuses a library where an id or a revision stands in one
and not in the other, and an id stands in one list, once. A `description` anywhere is refused.

An id is lowercase words joined by single hyphens or dots (`^[a-z0-9]+([-.][a-z0-9]+)*$`), the same grammar a manifest's
`capabilities` lists are held to (see [manifests.md](manifests.md)). An `importName` is refused when it names a Windows
device name such as `con` or `com1`, since a name that cannot be a file name cannot be the `<importName>.json` the layout
expects (see [layout.md](layout.md)).

## Bytes functions

A bytes function takes opaque bytes and answers opaque bytes: status 0 answers the result, any other status refuses and
its body, when there is one, says why in English. Each has the name a plugin calls it by, the exported symbol that
implements it, and the kind `bytes`. Every body is the library's, freed by the library's one `release` symbol, so a
declaration holding a bytes function must name that symbol. It may list the facts of the calling process it reads
(`environment`, `home`, `arguments`), each once. The kind values 1 and 3 are retired and never reused, as every kind is
append-only.

## Revisions, and what only the host sees

Every service and every contract states its `revision`, a whole number from 1: which revision of its contract the
library serves, as its header says it ([revisions.md](revisions.md)).

A service may state `"hostOnly": true`: the library offers it to the host that loads it and to no plugin. Every language
binds it for the host and registers it for nobody, so a plugin that needs it is refused and one that only wishes for it
goes without, as if the service were not there. Its revision is still checked against its description.

## Reading it

The reader refuses the first field that breaks a rule, naming its path (as `services[0].functions[1].symbol`) and a
fix. A field the format does not define is ignored at every level, `$schema` among them, so a declaration written for a
later version still loads. How a language binds the functions is the language layer's business and not the
declaration's.
