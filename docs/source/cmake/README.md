The two CMake modules the standard offers to libraries that depend on it. `weivel_record_contracts` adds the test holding a library's contracts to its record ([the revisions doc](../../revisions.md)). `weivel_describe` is the other, which runs `weivel-describe` at build time over a library's headers and adds the sources it writes to a target. The usage, every keyword and the constraints are stated at the top of the file, and what a description is and why it is generated is [the descriptions doc](../../descriptions.md)'s. It refuses to run from a directory other than the one defining the target, because CMake knows a generated source as generated only to its own directory.

<!-- generated: source-children -->
- [libffi.cmake](../../../cmake/libffi.cmake) - building the pinned libffi sibling from source per platform, static and with hidden symbols
- [weivel_describe.cmake](../../../cmake/weivel_describe.cmake) - the `weivel_describe` function: runs the program over headers at build time and adds its sources to a target
- [weivel_record.cmake](../../../cmake/weivel_record.cmake) - the `weivel_record_contracts` function: a test comparing a library's contracts with their record
<!-- end generated -->
