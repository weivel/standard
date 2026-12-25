A tiny project that calls `weivel_contract` and `weivel_carry_contracts` with the fault a scenario names, beside stand-ins for the targets the functions require, so their refusals are configured without building anything. `describe/arguments_check.cmake` configures it once per scenario and checks the refusal.

<!-- generated: source-children -->
- [CMakeLists.txt](../../../../../test/describe/arguments/CMakeLists.txt) - the project whose call to the functions each scenario refuses
- [inside/](inside/) - a folder below the one defining the target, where the functions must not be called
<!-- end generated -->
