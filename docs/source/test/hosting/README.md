A library in C that serves `weivel.host` alone, built for the record of that contract. Each library serving it carries it itself, so the standard's own record cannot hold it, and a change that broke who was built before would be caught by nothing.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../test/hosting/CMakeLists.txt) - the library, its text and the tests of its record
- [hosting.c](../../../../test/hosting/hosting.c) - its table, whose operations are never called
- [hosting.h](../../../../test/hosting/hosting.h) - the function answering it
<!-- end generated -->
