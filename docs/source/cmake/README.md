The two CMake modules the standard offers to libraries in C that depend on it, and the script one of their tests runs. `weivel_test_contracts` adds the tests holding a library's contracts to its record ([the revisions doc](../../revisions.md)) and to the offsets the compiler chose. `weivel_contract` and `weivel_carry_contracts` are the others, which write the text of a library's contracts from its headers at build time and give the library its bytes. The usage, every keyword and the constraints are stated at the top of each file, and what a description is and why it is generated is [the descriptions doc](../../descriptions.md)'s. It refuses to run from a directory other than the one defining the target, because CMake knows a generated source as generated only to its own directory.

<!-- generated: source-children -->
- [compare_offsets.cmake](../../../cmake/compare_offsets.cmake) - the test comparing the offsets the compiler chose with those computed from the text
- [libffi.cmake](../../../cmake/libffi.cmake) - building the pinned libffi sibling from source per platform, static and with hidden symbols
- [weivel_describe.cmake](../../../cmake/weivel_describe.cmake) - the `weivel_contract` and `weivel_carry_contracts` functions: the text of a library's contracts, written from its headers and carried by it
- [weivel_record.cmake](../../../cmake/weivel_record.cmake) - the `weivel_test_contracts` function: the tests comparing a library's contracts with their record, and their offsets with the compiler's
<!-- end generated -->
