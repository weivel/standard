# A file of calls

`weivel-library call` tests a library without a program of its own: it calls every operation through the text the
library carries and compares the answers with a file its author writes. It is the only test that finds two functions of
one shape in each other's place, and it asks no language of the author. The form is stated here and in
`tools/library/calls/lines.h`; the code is the folder beside that header.

```
weivel-calls 2
# a comment
example.words count {"text": "to call"} ok {"answer": {"words": 2, "longest": "call", "lengths": [2, 4]}}
example.words count {"text": "  "} refused {"refusal": {"detail": "the text holds no word"}}
example.words tell {"text": "to be", "listener": [{"hear": {"word": "to", "at": 0}}, {"hear": {"word": "be"}, "answers": "none"}]} none
example.store open {"path": "x"} ok {"store": "$one"}
example.store release_store {"store": "$one"} nothing
uncalled example.words reset "ends the program"
```

## A line

`<contract> <operation> <inputs> <status> <answers>`, parted by spaces. The first line names the form.

- **Inputs** are a JSON object of every input parameter by its name in the text, `null` for NULL. Counts are filled from
  the length of what they count. An answer or a refusal named here with `null` is handed in as NULL.
- **The status** is `ok`, `none`, `malformed`, `refused`, `out-of-memory` or `outcome-unknown`, and `nothing` for an
  operation that returns nothing.
- **Answers** may stand after `ok`, and `{"refusal": {...}}` after `refused`. No other status fills anything. Only what
  the line names is compared, exactly, and a list by its length too.
- **`uncalled <contract> <operation> "<why>"`** says that an operation is left out on purpose. A table that was answered
  is named here by its definition.

## A value

| kind in the text | written as |
|---|---|
| `u32`, `u64`, `i64`, `size` | a number; past 2^53 a decimal text, `"18446744073709551615"` |
| `u32` with an enum | the entry's name, or its number |
| `f64` | a number, `"nan"`, `"inf"` or `"-inf"` |
| `text` | a text, or `null` |
| `texts`, `array`, `bytes` | a list; bytes as numbers from 0 to 255 |
| `struct`, `pointer` to a struct | an object of the members that matter; one not named is empty, and `size` is never written |
| `value` | plain JSON; `{"$none": true}` is no value at all, which is not the value null |
| `handle`, `definition` | `"$name"` or `null`; a table handed in is the list of calls it hears |

As an answer `"$name"` keeps what was answered, and a later line hands it in. A kept table is also called, by a line that
begins with `$name` in the contract's place; a handle has no operations and is only ever handed in. Anywhere else a text that begins with `$` is a text. Kept handles are released when the
file ends, the last one first, or by a line that calls their release, after which the name is gone.

A table handed in is `[{"<operation>": {<arguments>}, "answers": "<status>"}, ...]`: the calls it must hear, in order.
`answers` is `ok` when left out.

## What is checked without asking

Before the first call the whole file is read against the text, so a wrong name or number is told and nothing has run.
After each call:

- An answer is filled on `ok` alone and a refusal on `refused` alone.
- Nothing is written behind the `size` its caller set.
- A struct's release empties it and keeps its `size`, and does nothing for an empty one and for NULL.
- A struct inside an answer states a `size` that reaches its first shape and every member the line names, and no list
  counts more than memory holds.

At the end the run is red for an operation never called, for one whose answers no line that ends `ok` compares, an empty
`{}` comparing nothing, and for a file without a single call. It prints members never compared, and operations so alike
that only the lines tell them apart.

`--caller older` runs the file as a program built before the library grew: each struct and table ends with its first
shape, and a line is skipped that gives or calls what such a program does not know. Put those lines last when a line
after them needs what they do. `--caller newer` runs it as a program whose structs are 16 bytes longer.

The program leaves with 0 when all agrees, 1 when the library answers otherwise, and 2 when the file is wrong. The
library runs in a process of its own, in the folder the program was started in. When it ends that process, with whatever
number, or a call has not come back after ten seconds (`--wait <seconds>` says another time), however much it prints
meanwhile, the call it happened in is named. Most often a struct is then laid out otherwise than its text says. The
process ends with everything the library started. What the library prints is kept apart and shown only when something is
wrong, its last 4096 bytes when it was more.

## What it does not reach

Contracts plugins provide and tables a library makes while a host runs, a table known only by a description made at run
time, a table handed in that must answer more than a status, a call such a table hears after the operation returned, and
several calls at once. It sees no memory that is never freed; a tool that watches memory does.

## How the form grows

A line never changes what it means. The number in the first line rises when a new form of line, status or value is
added, a program refuses a number above the one it knows, and form 1 stays readable. Form 2 added the status
`outcome-unknown`, which a file of form 1 does not say.
