# Closures

A language serving a C definition has to hand C a struct of function pointers. C, Go and TypeScript through its FFI can
make such a function at run time; Rust and Java cannot, and before this call each kept a fixed set of `extern "C"`
trampolines, one per operation and arity, which capped what it could serve (sixteen operations of up to six parameters,
no doubles). The standard already made such functions for the wire engine's stand-ins, so it offers the same to every
language: `include/weivel/closures.h` makes a C definition from a description, its every operation a libffi closure
calling one callback, and the language serves the whole definition through that one function.

## What a made definition is

`weivel_standard_closures_make` takes a description, a callback and a context. It runs the description check, then
lays out the struct the description's `definition` names: zeroed, its `size` set to the struct's size, its CONTEXT
member set to the context, and each operation's function pointer a closure of that operation's C signature. The
definition is the description's in every respect, so it can be handed to any C code, a library's service or another
language's binding, as the definition the description describes. Its limits are libffi's: any number of operations,
any number of parameters, as many doubles as the platform's calling convention passes. A description has no `float`
kind, so a definition taking one cannot be described and so cannot be made.

Every call reaches the callback with the context, the operation's index in the description's `operations` and the
arguments laid out as a HOST_NATIVE provider's SERVE carries them (see [the wire](wire.md)): one pointer per parameter
after the context, each pointing at that parameter's value as libffi passes it, inputs as themselves and every answer as
the pointer to the caller's empty place, which the callback fills. A language that serves HOST_NATIVE already reads
this layout, so one reader serves a definition made here and a call from another process alike. The callback's status
is the operation's answer; for a release, which answers nothing, it is ignored.

## Calling a described operation

The calling direction has the same limit and the same answer. A language that cannot type a C call at run time would
otherwise call an operation of a definition it holds through one typed call per arity and mix of doubles, which caps
what it can call. `include/weivel/calls.h` calls any operation of a definition laid out by a description, through the
libffi call interfaces the standard prepares for the closures.

`weivel_standard_calls_make` runs the description check and prepares each operation's call once;
`weivel_standard_calls_invoke` calls operation `n` of any definition the description lays out, and
`weivel_standard_calls_release` frees what make prepared. Make and release are a pair, as for closures, because
preparing a call costs an allocation per operation and the same description is called many times: a language keeps
the prepared calls beside the description, as the engine keeps one set per shape. The arguments are laid out exactly
as the closures' callback receives them, one pointer per parameter after the context, so a callback may hand its own
arguments on to invoke unchanged. The context is not among them: invoke reads it from the definition's CONTEXT
member, as the definition's own caller would, and hands NULL when the struct has none.

Invoke answers OK when it called the operation, and sets the operation's own status apart from it, so a REFUSED the
operation answered is never read as a call that did not happen. Without a call it answers MALFORMED for a NULL
required argument, a NULL pointer among the arguments or an operation index past the description's, and REFUSED for
an operation the definition does not offer: its function pointer NULL, or lying past the definition's `size`, as a
definition built against an older, shorter struct holds it. An operation of more than 64 parameters gathers them in
an allocation, and answers OUT_OF_MEMORY when that fails. Prepared calls hold no lock and map no executable memory;
any thread may invoke through them at once.

## Threads and lifetime

A made definition is called from any thread, concurrently, and each call runs the callback on the caller's thread: the
closures read only what make wrote, and hold no lock. The callback is the language's, so it is as thread-safe as the
language makes it.

The definition lives until `weivel_standard_closures_release`. The description must live only until
`weivel_standard_closures_make` returns, which copies what the calls need, so a definition may outlive the library its
description lies in. Release frees the closures' code, so no call may be running into the definition or start after it: libffi cannot tell a closure called
after its release from one still held, and the call runs freed memory. A language therefore ends its holders' use of
the definition first, as it would before freeing any C definition it served, and only then releases. The standard does
not count calls in flight for it, since counting could not stop a call that starts after the count reads 0.

## Memory that is executable

The closures are libffi's, built as `cmake/libffi.cmake` builds it, and which pages they take depends on the platform:

- Linux on x86-64 and x86, and on AArch64 with 4 KB or 16 KB pages: no page is both writable and executable. libffi's
  static trampolines map a page of the library twice, once for the code and once for the data.
- macOS arm64: none either, the trampoline table being mapped from the binary.
- Everything else, Windows (`PAGE_EXECUTE_READWRITE`, measured on x64 and Win32), macOS x86-64, the BSDs, MinGW and
  AArch64 Linux with 64 KB pages among them: closure pages are writable and executable. libffi's static trampolines are
  built for Linux and Cygwin alone, since `tramp.c` provides them nowhere else, and on Linux it gives them up when the
  page size exceeds its trampoline map (16 KB on AArch64), falling back to writable executable pages, or to one file
  mapped twice where SELinux forbids those.

Where the system forbids executable memory, make answers REFUSED with a PLATFORM_REFUSED refusal naming that, rather
than OUT_OF_MEMORY. On Windows that is Arbitrary Code Guard, read from the process's dynamic code policy when libffi's
allocation fails; elsewhere it is libffi's allocation failing with EPERM or EACCES, which is as much as POSIX tells.
libffi keeps the pages it mapped and serves later closures from them, so a policy turned on after a closure was made
does not stop later makes while those pages have room: a process that means to forbid dynamic code turns the policy
on before its first closure.

## The stand-ins are made the same way

The wire engine's stand-ins (`src/wire_engine_stand_in.c`) lay out their definitions through the same code
(`src/closures.c`), and the engine calls the definitions it serves through the same call as invoke (`src/calls.c`): the
engine prepares each operation's libffi signature once per description and every stand-in of that description borrows
them, while `weivel_standard_closures_make` prepares its own for each definition it makes. A stand-in's callback is the
engine's, carrying the call across or refusing it once the stand-in was let go.
