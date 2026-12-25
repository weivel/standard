`weivel-describe`, which writes the text of a contract from the C header that declares its definition. It is built from four layers: reading (`tokens.c` splits a header into tokens, `parse.c` reads declarations from them, `resolve.c` resolves each to what a description holds and applies the rules a description needs, `cancels.c` resolves the `@cancels` tags), the model that holds the result (`model.c`), writing (`contract.c` makes the text of one contract from the model alone, `source.c` the C sources made of a text) and the program (`program.c` reads the command line, `main.c` and the `platform_*` files give it its arguments as UTF-8 and write the output). The reader is a static library of its own so the tests can reach it alone. What the program accepts and refuses, and why it writes what it writes, is [the descriptions doc](../../../descriptions.md)'s; the grammar is stated at the head of `reader.h`.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../tools/describe/CMakeLists.txt) - the libraries, their testing builds and the program
- [cancels.c](../../../../tools/describe/cancels.c) - resolving each `@cancels` tag into the operation it cancels and a copy for every scalar and text the cancel takes
- [contract.c](../../../../tools/describe/contract.c) - making the text of one contract from the model, and joining several texts
- [contract.h](../../../../tools/describe/contract.h) - what a contract is to be, and the texts it copies nested ones from
- [directives.c](../../../../tools/describe/directives.c) - refusing a preprocessor line that may move a struct's members
- [directives.h](../../../../tools/describe/directives.h) - which preprocessor lines those are
- [main.c](../../../../tools/describe/main.c) - the program's entry point
- [model.c](../../../../tools/describe/model.c) - the model: releasing it, looking a type or enum up by name, and reaching every struct and definition a definition holds
- [model.h](../../../../tools/describe/model.h) - the model of a library's headers: structs, enums, handles, members, operations and where each was declared
- [output.c](../../../../tools/describe/output.c) - writing what a run made only when it changed, and ending one that made nothing
- [output.h](../../../../tools/describe/output.h) - how a run ends, the same for every form
- [parse.c](../../../../tools/describe/parse.c) - reading declarations from tokens into the model, in the grammar's few forms
- [platform.h](../../../../tools/describe/platform.h) - the program's arguments as UTF-8 and writing its output
- [platform_posix.c](../../../../tools/describe/platform_posix.c) - the platform functions on POSIX
- [platform_windows.c](../../../../tools/describe/platform_windows.c) - the platform functions on Windows, which read the wide command line
- [program.c](../../../../tools/describe/program.c) - the command line and the run of each form: `--text`, `--join`, `--embed` and `--offsets`
- [program.h](../../../../tools/describe/program.h) - the program apart from its command line, and its exit codes
- [reader.c](../../../../tools/describe/reader.c) - reading headers: tokens, declarations, resolution
- [reader.h](../../../../tools/describe/reader.h) - the grammar of the headers it reads and refuses
- [reading.h](../../../../tools/describe/reading.h) - the functions the reading steps share
- [resolve.c](../../../../tools/describe/resolve.c) - resolving every spelled item to its kind, count, enum and release, and refusing what has none
- [source.c](../../../../tools/describe/source.c) - the two C sources made of a text: its bytes, and the program printing the compiler's offsets
- [source.h](../../../../tools/describe/source.h) - what each of the two sources is for
- [text.c](../../../../tools/describe/text.c) - the copy of a text the reader and both platforms keep
- [tokens.c](../../../../tools/describe/tokens.c) - splitting a header into tokens, keeping docs and directives
- [tokens.h](../../../../tools/describe/tokens.h) - the token kinds and the tokenizer
<!-- end generated -->
