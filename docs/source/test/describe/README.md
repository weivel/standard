The headers and scripts the `weivel-describe` tests read: headers that must be described a certain way (`cancels.h`, `clauses.h`, `cycles.h`, `described_beside.h`, `enums.h`, `every_form.h`, `handed_in.h`, `nested.h` and its remote, `no_revision.h`, `plurals_and_owners.h`, `restated.h`, `self_reference.h`, `skipped.h`, `status_named.h`), the headers that must be refused in `refused/`, and the CMake script that runs the program as a user would and checks what it prints and leaves. The grammar they hold the program to is stated at the head of `tools/describe/reader.h`.

<!-- generated: source-children -->
- [arguments/](arguments/) - a project whose calls to the CMake functions must each be refused
- [arguments_check.cmake](../../../../test/describe/arguments_check.cmake) - configures the arguments project once per scenario and checks the refusal
- [cancels.h](../../../../test/describe/cancels.h) - a definition with both forms of `@cancels`, one copying through a pointer to a struct
- [clauses.h](../../../../test/describe/clauses.h) - a header whose docs bind enums to fields clause by clause
- [cycles.h](../../../../test/describe/cycles.h) - structs that point at themselves and at each other in rings
- [described_beside.h](../../../../test/describe/described_beside.h) - definitions known only when answered, each beside the description that describes it
- [enums.h](../../../../test/describe/enums.h) - enums numbered in every way the grammar reads
- [every_form.h](../../../../test/describe/every_form.h) - a member of every kind and an operation of every parameter form
- [handed_in.h](../../../../test/describe/handed_in.h) - a definition a caller hands in as an operation's input
- [nested.h](../../../../test/describe/nested.h) - a definition answering two others, one declared here and one described elsewhere, and an operation that blocks
- [nested_remote.h](../../../../test/describe/nested_remote.h) - a definition another library describes
- [no_revision.h](../../../../test/describe/no_revision.h) - a definition that states no revision, so it is no contract
- [offsets_check.cmake](../../../../test/describe/offsets_check.cmake) - the comparison of offsets fails on a text that says a member wider than its header
- [plurals_and_owners.h](../../../../test/describe/plurals_and_owners.h) - counts named for plural arrays, and handles pointed at as const
- [refused/](refused/) - one header per way a header falls outside the grammar
- [restated.h](../../../../test/describe/restated.h) - a service whose library restates the status, refusal and value types
- [restated_types.h](../../../../test/describe/restated_types.h) - the restated types, declared in a header read after the one that uses them
- [self_reference.h](../../../../test/describe/self_reference.h) - a struct pointing at its own type, spelled both ways C allows
- [skipped.h](../../../../test/describe/skipped.h) - preprocessor lines, comments and macros the reader must skip without losing a doc
- [status_named.h](../../../../test/describe/status_named.h) - a status type that is an enum, which a doc may name without binding it
- [text_check.cmake](../../../../test/describe/text_check.cmake) - runs the program for texts as an author's build does: written, joined, unchanged, refused
<!-- end generated -->
