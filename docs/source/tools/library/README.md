`weivel-library`, for whoever writes a library in any language that can carry [a text](../../../contracts.md): `check` holds a built library against its declaration, its text and the standard's own contracts, `layout` prints every size and offset on the machine it runs on, `header` writes a C header of a text, leaving to other headers the types it is told they declare, `text` prints what a library carries, and `call` calls it as [a file of calls](../../../calls.md) says and compares its answers. The commands are functions apart from the program, so the tests call them; the usage stands at the head of `main.c`. Its arguments are read by `weivel-describe`'s platform functions, and a copy of a standard contract is judged by `weivel-record`'s comparison.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../tools/library/CMakeLists.txt) - the commands, their testing build and the program
- [beside.c](../../../../tools/library/beside.c) - finding the one library beside a declaration, and telling a text from a declaration
- [beside.h](../../../../tools/library/beside.h) - what the files on the command line are
- [calls/](calls/) - `call`: a file of calls read, made ready and run
- [check.c](../../../../tools/library/check.c) - symbols, table sizes, one table for each contract, and copies of the standard's contracts
- [checked.c](../../../../tools/library/checked.c) - what a made header asks of the types other headers declare: each spelled again as its contract says it, for the compiler to compare
- [checked.h](../../../../tools/library/checked.h) - its declarations
- [declared.c](../../../../tools/library/declared.c) - spelling a struct, an operation and an enum in C, and the names C, C++ and the headers keep for themselves
- [declared.h](../../../../tools/library/declared.h) - one declaration as its doc and its body
- [header.c](../../../../tools/library/header.c) - every name once, each struct after those it holds, and what the standard's headers and the author's own declare included
- [layout.c](../../../../tools/library/layout.c) - the layout of a text's structs and of the standard's own
- [library.h](../../../../tools/library/library.h) - the commands
- [main.c](../../../../tools/library/main.c) - the program: arguments, what they name, and exit codes
<!-- end generated -->
