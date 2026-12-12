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

## Threads and lifetime

A made definition is called from any thread, concurrently, and each call runs the callback on the caller's thread: the
closures read only what make wrote, and hold no lock. The callback is the language's, so it is as thread-safe as the
language makes it.

The definition lives until `weivel_standard_closures_release`, and the description must outlive it. Release frees the
closures' code, so no call may be running into the definition or start after it: libffi cannot tell a closure called
after its release from one still held, and the call runs freed memory. A language therefore ends its holders' use of
the definition first, as it would before freeing any C definition it served, and only then releases. The standard does
not count calls in flight for it, since counting could not stop a call that starts after the count reads 0.

## Memory that is executable

The closures are libffi's, built as `cmake/libffi.cmake` builds it. On Linux no page is both writable and executable:
libffi's static trampolines map a page of the library twice. On macOS arm64 the trampoline table is mapped from the
binary. On macOS x86-64 libffi maps its closure pages writable and executable, and maps one file twice only when the
system refuses that; on Windows it allocates them writable and executable with no fallback, so a process forbidding
such pages cannot make a definition there.

## The stand-ins are made the same way

The wire engine's stand-ins (`src/wire_engine_stand_in.c`) lay out their definitions through the same code
(`src/closures.c`): the engine prepares each operation's libffi signature once per description and every stand-in of
that description borrows them, while `weivel_standard_closures_make` prepares its own for each definition it makes. A
stand-in's callback is the engine's, carrying the call across or refusing it once the stand-in was let go.
