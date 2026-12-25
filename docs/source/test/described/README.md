A neutral library, written in C, of two definition services, the mirror and the walker, carrying their text and built as a shared library for tests only, with its declaration (`library.json`) and two faulty copies of it. Beside the mirror it answers one that does not offer `halve`. It is how the standard proves a contract can be bound as a host binds it: the tests load the library at run time through `loader.c`, so its symbols are proven exported across a shared-library boundary rather than resolved at link time, call every member kind through the descriptions, and check that each faulty text is refused. Nothing here is linked into the standard or exported by it.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../test/described/CMakeLists.txt) - the library, for the standard's own build and any that added the standard
- [described.c](../../../../test/described/described.c) - the mirror and the walker, the two definitions the tests bind
- [described.h](../../../../test/described/described.h) - their declarations, in every member kind
- [loader.c](../../../../test/described/loader.c) - loading the shared library at run time on each platform
- [loader.h](../../../../test/described/loader.h) - the loader's functions
- [variants.c](../../../../test/described/variants.c) - the text the library carries, and the same text with one fault each
<!-- end generated -->
