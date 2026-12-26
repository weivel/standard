A project that has a header of its own and makes another of its contracts, built for tests only. The build makes `orchard_contracts.h` with `weivel-library header`, leaving the types of `orchard.h` to it, and one program includes both, compiled as C and as C++. `orchard.contracts` is the text both headers declare. The C++ files are written by the build.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../test/beside/CMakeLists.txt) - making the header, the programs of both languages, and each faulty header a compiler has to refuse
- [beside.c](../../../../test/beside/beside.c) - both headers in one file, and a table of the made one filled with functions of the project's types
- [orchard.h](../../../../test/beside/orchard.h) - the project's own header: its status, its refusal, a handle, an enum and two structs
<!-- end generated -->
