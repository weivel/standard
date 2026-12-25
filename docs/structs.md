# The standard's own structs

A library that carries its contracts as [a text](contracts.md) lays its own structs out in its own language, and a few
structs are the standard's: the value node with its entry and answer tree, and, for a library that hands out a
[description](descriptions.md) made at run time, the description and its parts. Their C declarations are in
`include/weivel/value.h` and `include/weivel/description.h`. This page says the same without C, together with the
numbers the names stand for.

`weivel-library layout` prints this list for the machine it runs on, and `weivel-library layout <library.json>` or
`weivel-library layout <text>` the sizes and offsets of a library's own contracts. What is below is a 64-bit machine's.
The test `library_layout` holds it to what the compiler lays out, the sizes and offsets on every 64-bit platform CI
builds and the names, kinds and numbers on the 32-bit ones too.

## Reading the list

- `struct <name> <size>`, then `member <struct> <name> <kind> <offset> <size>` for each of its members in order. A kind
  is the text's word for it; `array` is a pointer to the first of as many as the next `size` says, and
  `function` a function's address.
- `number <name> <number>`: the status every operation answers, and the kinds of a value.
- `kind`, `role` and `return`, `<word> <number>`: what a description stores for each of the text's words.

A `size` that begins a struct is the size of that struct as its maker knows it, so a later version can add members.

```text
struct weivel_standard_value 56
member weivel_standard_value kind u32 0 4
member weivel_standard_value boolean u32 4 4
member weivel_standard_value number f64 8 8
member weivel_standard_value text text 16 8
member weivel_standard_value length size 24 8
member weivel_standard_value items array 32 8
member weivel_standard_value entries array 40 8
member weivel_standard_value count size 48 8
struct weivel_standard_entry 72
member weivel_standard_entry key text 0 8
member weivel_standard_entry key_length size 8 8
member weivel_standard_entry value value 16 56
struct weivel_standard_value_tree 72
member weivel_standard_value_tree size u32 0 4
member weivel_standard_value_tree root value 8 56
member weivel_standard_value_tree storage storage 64 8
struct weivel_standard_description 144
member weivel_standard_description size u32 0 4
member weivel_standard_description definition text 8 8
member weivel_standard_description types array 16 8
member weivel_standard_description type_count size 24 8
member weivel_standard_description enums array 32 8
member weivel_standard_description enum_count size 40 8
member weivel_standard_description operations array 48 8
member weivel_standard_description operation_count size 56 8
member weivel_standard_description blocking texts 64 8
member weivel_standard_description blocking_count size 72 8
member weivel_standard_description definitions array 80 8
member weivel_standard_description definition_count size 88 8
member weivel_standard_description answered_by function 96 8
member weivel_standard_description borrowing texts 104 8
member weivel_standard_description borrowing_count size 112 8
member weivel_standard_description cancels array 120 8
member weivel_standard_description cancel_count size 128 8
member weivel_standard_description revision u32 136 4
struct weivel_standard_described_type 40
member weivel_standard_described_type name text 0 8
member weivel_standard_described_type size size 8 8
member weivel_standard_described_type first_shape size 16 8
member weivel_standard_described_type members array 24 8
member weivel_standard_described_type member_count size 32 8
struct weivel_standard_described_member 56
member weivel_standard_described_member name text 0 8
member weivel_standard_described_member offset size 8 8
member weivel_standard_described_member size size 16 8
member weivel_standard_described_member kind u32 24 4
member weivel_standard_described_member element u32 28 4
member weivel_standard_described_member type text 32 8
member weivel_standard_described_member count text 40 8
member weivel_standard_described_member release text 48 8
struct weivel_standard_described_enum 24
member weivel_standard_described_enum name text 0 8
member weivel_standard_described_enum entries array 8 8
member weivel_standard_described_enum entry_count size 16 8
struct weivel_standard_described_enum_entry 16
member weivel_standard_described_enum_entry name text 0 8
member weivel_standard_described_enum_entry number u32 8 4
struct weivel_standard_described_operation 40
member weivel_standard_described_operation name text 0 8
member weivel_standard_described_operation offset size 8 8
member weivel_standard_described_operation returns u32 16 4
member weivel_standard_described_operation parameters array 24 8
member weivel_standard_described_operation parameter_count size 32 8
struct weivel_standard_described_parameter 48
member weivel_standard_described_parameter name text 0 8
member weivel_standard_described_parameter kind u32 8 4
member weivel_standard_described_parameter role u32 12 4
member weivel_standard_described_parameter element u32 16 4
member weivel_standard_described_parameter type text 24 8
member weivel_standard_described_parameter count text 32 8
member weivel_standard_described_parameter release text 40 8
struct weivel_standard_described_cancel 32
member weivel_standard_described_cancel operation text 0 8
member weivel_standard_described_cancel cancelled text 8 8
member weivel_standard_described_cancel copies array 16 8
member weivel_standard_described_cancel copy_count size 24 8
struct weivel_standard_described_copy 16
member weivel_standard_described_copy to text 0 8
member weivel_standard_described_copy from text 8 8
number WEIVEL_STATUS_OK 0
number WEIVEL_STATUS_NONE 1
number WEIVEL_STATUS_MALFORMED 2
number WEIVEL_STATUS_REFUSED 3
number WEIVEL_STATUS_OUT_OF_MEMORY 4
number WEIVEL_STANDARD_VALUE_NONE 0
number WEIVEL_STANDARD_VALUE_NULL 1
number WEIVEL_STANDARD_VALUE_BOOLEAN 2
number WEIVEL_STANDARD_VALUE_NUMBER 3
number WEIVEL_STANDARD_VALUE_TEXT 4
number WEIVEL_STANDARD_VALUE_LIST 5
number WEIVEL_STANDARD_VALUE_RECORD 6
kind none 0
kind u32 1
kind u64 2
kind i64 3
kind f64 4
kind size 5
kind text 6
kind texts 7
kind bytes 8
kind struct 9
kind pointer 10
kind array 11
kind value 12
kind handle 13
kind context 14
kind storage 15
kind definition 16
kind description 17
kind described-definition 18
role none 0
role input 1
role answer 2
role refusal 3
return none 0
return status 1
return nothing 2
```
