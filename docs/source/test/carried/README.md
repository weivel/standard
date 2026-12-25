A shared library that carries its contracts as a text, built for tests only and checked by `weivel-library` as its author would check it: one contract it answers, one plugins provide, one made at run time that nests the standard's config, and a service of bytes. `carried_given_contracts` answers the text of a file instead, so a test can hand the library a faulty one. `carried.txt` was written by `weivel-describe` from `carried.h`.

<!-- generated: source-children -->
- [carried.c](../../../../test/carried/carried.c) - the tables, the bytes function and the functions answering a text
- [carried.h](../../../../test/carried/carried.h) - the three definitions
- [embed.cmake](../../../../test/carried/embed.cmake) - writes the text into a C source as bytes
<!-- end generated -->
