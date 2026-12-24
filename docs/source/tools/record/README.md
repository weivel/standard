`weivel-record`, which holds a library's contracts to the text it committed of them. `render.c` writes that text from the descriptions the built library answers, `compare.c` judges what was recorded against what is there now, and `main.c` with the `symbols_*` files loads the library and carries out `check`, `write` and `replace`. What a contract may change, and what each command is for, is [the revisions doc](../../../revisions.md)'s; the record's lines are stated at the head of `record.h`. Its arguments and its writing of files are `weivel-describe`'s platform functions.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../tools/record/CMakeLists.txt) - the comparison as a library the tests link, and the program
- [compare.c](../../../../tools/record/compare.c) - judging a recorded contract against what the library holds now
- [main.c](../../../../tools/record/main.c) - the command line and what each command does
- [record.h](../../../../tools/record/record.h) - the record's lines, and the functions writing and comparing it
- [render.c](../../../../tools/record/render.c) - writing the record from a declaration and its descriptions
- [symbols.h](../../../../tools/record/symbols.h) - opening a library and finding a description it exports
- [symbols_posix.c](../../../../tools/record/symbols_posix.c) - the same on POSIX
- [symbols_windows.c](../../../../tools/record/symbols_windows.c) - the same on Windows, by the wide path
<!-- end generated -->
