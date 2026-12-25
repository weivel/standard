What `weivel-describe`, `weivel-record` and `weivel-library` share: the one writer of a text of contracts, so what each of them says of a contract is the same text, and a built library met as a host meets it, its declaration read, its module loaded and the text it carries compared with the declaration. The form of the text is [the contracts doc](../../../contracts.md)'s.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../tools/contracts/CMakeLists.txt) - the shared library and its testing build
- [carried.c](../../../../tools/contracts/carried.c) - reading a declaration, a text and the text a library carries, and whether declaration and text agree
- [carried.h](../../../../tools/contracts/carried.h) - a built library as the tools hold it
- [compared.c](../../../../tools/contracts/compared.c) - the first operation, struct, enum or nested definition two descriptions differ in
- [compared.h](../../../../tools/contracts/compared.h) - what counts as the same
- [loaded.h](../../../../tools/contracts/loaded.h) - opening a library and finding a function it exports
- [loaded_posix.c](../../../../tools/contracts/loaded_posix.c) - the same on POSIX
- [loaded_windows.c](../../../../tools/contracts/loaded_windows.c) - the same on Windows, by the wide path
- [written.c](../../../../tools/contracts/written.c) - writing contracts from their descriptions
- [written.h](../../../../tools/contracts/written.h) - the writer's functions, and who names the contracts nested ones were copied from
<!-- end generated -->
