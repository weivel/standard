A project that has a header of its own and makes another of its contracts, built for tests only. The build makes `orchard_contracts.h` with `weivel-library header`, leaving the types of `orchard.h` to it, and one program includes both, compiled as C and as C++.

<!-- generated: source-children -->
- [beside.c](../../../../test/beside/beside.c) - both headers in one file, and a table of the made one filled with functions of the project's types
- [beside.cpp](../../../../test/beside/beside.cpp) - the same file as C++
- [orchard.contracts](../../../../test/beside/orchard.contracts) - the text both headers declare
- [orchard.h](../../../../test/beside/orchard.h) - the project's own header: its status, its refusal, a handle, an enum and two structs
<!-- end generated -->
