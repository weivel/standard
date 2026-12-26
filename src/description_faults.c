#include "description_faults.h"

#define INVALID WEIVEL_STANDARD_REFUSAL_INVALID_VALUE
#define MISSING WEIVEL_STANDARD_REFUSAL_MISSING_FIELD
#define DUPLICATE WEIVEL_STANDARD_REFUSAL_DUPLICATE

static const described_fault FAULTS[DESCRIPTION_FAULT_COUNT] = {
    [FAULT_NAME_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "set %s"},
         {NULL, NULL}},
    [FAULT_TYPE_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "set %s"},
         {"%s is `-`, and its kind needs one",
          "write what it holds as %s: a struct, a handle or a definition by its name, or, for a "
          "`described-definition`, the member holding its description"}},
    [FAULT_COUNT_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "set %s"},
         {"%s is `-`, and its kind needs one",
          "write what counts it, which stands beside it and has the kind `size`, as %s"}},
    [FAULT_RELEASE_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "set %s"},
         {"%s is `-`, and a handle needs one", "write the operation that frees it, one answering `nothing`, as %s"}},
    [FAULT_LIST_MISSING] =
        {MISSING,
         {"%s is NULL beside a count above zero", "point %s at its items, or set its count to 0"},
         {NULL, NULL}},
    [FAULT_NAME_REPEATED] =
        {DUPLICATE,
         {"%s repeats a name listed before it", "give each item of its list its own name, so %s names one thing"},
         {NULL, NULL}},
    [FAULT_OPERATION_NAME_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "set %s to the name of an operation"},
         {NULL, NULL}},
    [FAULT_OPERATION_LISTED_TWICE] =
        {DUPLICATE,
         {"%s repeats a name listed before it", "name each operation once, so %s is listed once"},
         {NULL, NULL}},
    [FAULT_NESTED_MISSING] =
        {MISSING,
         {"%s is NULL, and a description requires it", "point %s at the description of the definition it describes"},
         {NULL, NULL}},
    [FAULT_NESTED_TOO_SMALL] =
        {INVALID,
         {"%s is below the description's first shape", "set %s to sizeof the description, as the library compiled it"},
         {NULL, NULL}},
    [FAULT_NESTED_REPEATED] =
        {DUPLICATE,
         {"%s repeats the definition of a description listed before it",
          "describe each definition once, so %s names one description"},
         {NULL, NULL}},
    [FAULT_KIND_UNKNOWN] =
        {INVALID,
         {"%s is not a kind weivel/description.h publishes", "set %s to a weivel_standard_described_kind"},
         {NULL, NULL}},
    [FAULT_POINTER_ELEMENT] =
        {INVALID,
         {"%s is not STRUCT or VALUE, the elements a pointer points at", "set %s to STRUCT or VALUE"},
         {"%s is neither `struct` nor `value`, the elements a `pointer` has", "write `struct` or `value` as %s"}},
    [FAULT_ARRAY_ELEMENT] =
        {INVALID,
         {"%s is not a scalar, STRUCT or VALUE, the elements an array holds, a text array being TEXTS",
          "set %s to the kind of the array's elements, or describe an array of texts as TEXTS"},
         {"%s is none an `array` has: `u32`, `u64`, `i64`, `f64`, `size`, `struct` or `value`",
          "write one of those as %s, or, for an array of texts, the kind `texts` and the element `none`"}},
    [FAULT_DESCRIPTION_NOT_BESIDE] =
        {INVALID,
         {"%s names no member beside it", "name in %s the member beside it holding its description"},
         {"%s names no member beside it", "write the member beside it that holds its description as %s"}},
    [FAULT_DESCRIPTION_OF_OTHER_KIND] =
        {INVALID,
         {"%s names a member beside it that is not of kind DESCRIPTION",
          "name in %s the member beside it holding its description"},
         {"%s names a member beside it that is not of kind `description`",
          "write the member beside it that holds its description as %s"}},
    [FAULT_STRUCT_UNKNOWN] =
        {INVALID,
         {"%s names a struct the description does not hold", "add the struct %s names to the description's types"},
         {"%s names a struct its definition does not hold",
          "write a struct of the same definition as %s, or add the one it names with a `struct` line"}},
    [FAULT_ENUM_UNKNOWN] =
        {INVALID,
         {"%s names an enum the description does not hold",
          "add the enum %s names to the description's enums, or set it to NULL"},
         {"%s names an enum its definition does not hold",
          "add the enum with an `enum` line, or write `-` as %s when it holds no enum"}},
    [FAULT_DEFINITION_UNKNOWN] =
        {INVALID,
         {"%s names a definition no description of `definitions` defines",
          "add the description of the definition %s names to the description's definitions"},
         {"%s names a definition its contract does not hold",
          "add that definition to the contract with a `definition` line, or write one the contract holds as %s"}},
    [FAULT_COUNT_NOT_BESIDE] =
        {INVALID,
         {"%s names nothing beside it", "name the size_t beside it in %s"},
         {"%s names nothing beside it", "write what counts it, which stands beside it and has the kind `size`, as %s"}},
    [FAULT_COUNT_OF_OTHER_KIND] =
        {INVALID,
         {"%s names something beside it that is not of kind SIZE", "name the size_t that counts it in %s"},
         {"%s names something beside it that is not of kind `size`",
          "write what counts it, which stands beside it and has the kind `size`, as %s"}},
    [FAULT_RELEASE_UNKNOWN] =
        {INVALID,
         {"%s names an operation the description does not hold",
          "name the release that frees it in %s, as the description's operations list it"},
         {"%s names an operation its definition does not hold",
          "write the operation of the same definition that frees it as %s"}},
    [FAULT_MEMBER_SIZE] =
        {INVALID,
         {"%s is not the size a member of its kind has", "set %s to sizeof the member, as the header declares it"},
         {NULL, NULL}},
    [FAULT_MEMBER_PAST_ITS_STRUCT] =
        {INVALID,
         {"%s puts the member past the end of its struct",
          "set %s to offsetof the member, and the struct's size to its sizeof"},
         {NULL, NULL}},
    [FAULT_DESCRIPTION_NAMED_TWICE] =
        {DUPLICATE,
         {"%s names a description another member already names",
          "give each described definition a DESCRIPTION member of its own, and name it in %s"},
         {"%s names a description another member already names",
          "give each described definition a member of kind `description` of its own, and write that one as %s"}},
    [FAULT_FIRST_SHAPE_PAST_ITS_STRUCT] =
        {INVALID,
         {"%s lies past the end of its struct", "set %s to the offset just past the field the first shape ends at"},
         {NULL, NULL}},
    [FAULT_SECOND_FILLING_MEMBER] =
        {INVALID,
         {"%s lays a second STRUCT member over the whole of its struct, where no C struct lays two members over "
          "each other",
          "set %s to offsetof the member, and its size to its sizeof"},
         {NULL, NULL}},
    [FAULT_STRUCT_IN_ITSELF] =
        {INVALID,
         {"%s names a struct that is, or holds by value, the struct holding it, so no struct of that cycle has a "
          "finite size",
          "point at the struct %s names through a POINTER or an ARRAY, as a struct reaching itself must"},
         {NULL, NULL}},
    [FAULT_MEMBER_KIND_ON_PARAMETER] =
        {INVALID,
         {"%s is DESCRIPTION or DESCRIBED_DEFINITION, which only a member holds",
          "describe %s by another kind, or carry the definition and its description in a struct the operation takes "
          "or answers"},
         {"%s is `description` or `described-definition`, which only a member has",
          "write another kind as %s, or carry the definition and its description in a struct the operation takes or "
          "answers"}},
    [FAULT_ROLE_UNKNOWN] =
        {INVALID,
         {"%s is not a role weivel/description.h publishes", "set %s to INPUT, ANSWER or REFUSAL"},
         {NULL, NULL}},
    [FAULT_VALUE_ON_INPUT] =
        {INVALID,
         {"%s is VALUE on an input, which only an answer tree is",
          "describe an input value as a POINTER of VALUE in %s"},
         {"%s is `value` on an input, which only an answer has", "write `pointer` as %s, and `value` as its element"}},
    [FAULT_RETURN_UNKNOWN] =
        {INVALID,
         {"%s is not a return weivel/description.h publishes", "set %s to STATUS or NOTHING"},
         {NULL, NULL}},
    [FAULT_OPERATION_PAST_ITS_DEFINITION] =
        {INVALID,
         {"%s puts the operation past the end of the definition's struct",
          "set %s to offsetof the operation's function pointer in the definition"},
         {NULL, NULL}},
    [FAULT_ELEMENT_UNUSED] =
        {INVALID,
         {"%s is set, and its kind leaves it unused", "set %s to NONE: only a POINTER or an ARRAY reaches one"},
         {"%s is set, and its kind leaves it unused", "write `none` as %s: only a `pointer` or an `array` has one"}},
    [FAULT_TYPE_UNUSED] =
        {INVALID,
         {"%s is set, and its kind leaves it unused",
          "set %s to NULL: only a struct, a U32 holding an enum, a handle or a definition names a type, and a "
          "described definition its description"},
         {"%s is set, and its kind leaves it unused",
          "write `-` as %s: only a struct, a `u32` holding an enum, a `handle` or a `definition` names a type, and "
          "a `described-definition` its description"}},
    [FAULT_COUNT_UNUSED] =
        {INVALID,
         {"%s is set, and its kind leaves it unused", "set %s to NULL: only texts, bytes or an array is counted"},
         {"%s is set, and its kind leaves it unused",
          "write `-` as %s: only `texts`, `bytes` or an `array` is counted"}},
    [FAULT_DEFINITION_RELEASED] =
        {INVALID,
         {"%s is set, and its kind leaves it unused",
          "set %s to NULL: a definition lives as long as what carried it, so nothing frees it"},
         {"%s is set, and its kind leaves it unused",
          "write `-` as %s: a definition lives as long as what carried it, so nothing frees it"}},
    [FAULT_RELEASE_UNUSED] =
        {INVALID,
         {"%s is set, and its kind leaves it unused",
          "set %s to NULL: only a handle, an answer or a refusal is freed by a release"},
         {"%s is set, and its kind leaves it unused",
          "write `-` as %s: only a `handle`, an answer or a refusal is freed by a release"}},
    [FAULT_RELEASE_ANSWERS_STATUS] =
        {INVALID,
         {"%s names an operation answering a status, where a release answers nothing",
          "name in %s the release that frees it, an operation answering NOTHING"},
         {"%s names an operation answering `status`, where a release answers `nothing`",
          "write the release that frees it, an operation answering `nothing`, as %s"}},
    [FAULT_CONTEXT_OUTSIDE_DEFINITION] =
        {INVALID,
         {"%s is CONTEXT outside the definition's struct, which alone holds one",
          "describe %s by the kind of what it holds, or move the context to the definition"},
         {"%s is `context` outside the definition's own struct, which alone holds one",
          "write the kind of what it holds as %s, or move the context to the definition's own struct"}},
    [FAULT_SECOND_CONTEXT] =
        {INVALID,
         {"%s is a second CONTEXT, where the definition holds one",
          "describe the definition's one context once, and %s by the kind of what it holds"},
         {"%s is a second `context`, where the definition's own struct holds one",
          "keep one member of kind `context`, and write the kind of what this one holds as %s"}},
    [FAULT_CONTEXT_PAST_FIRST_SHAPE] =
        {INVALID,
         {"%s puts the context past the definition's first shape",
          "declare the context, which %s places, inside the definition's first shape"},
         {"%s is the context, and stands past the definition's first shape",
          "count %s into the first shape, the last number of the `struct` line above it"}},
    [FAULT_DEFINITION_WITHOUT_SIZE] =
        {INVALID,
         {"%s does not begin the definition's struct with its size, a U32 named size at offset 0",
          "declare the definition's first member as uint32_t size, and describe it first in %s"},
         {"%s begins the definition's own struct, which has to begin with its size",
          "let `member size u32 none - - -` be the first member, before %s, and let the `struct` line above say "
          "`sized` and how many members its first shape holds, the context among them"}},
    [FAULT_SIZE_OF_OTHER_KIND] =
        {INVALID,
         {"%s does not begin the definition's struct with its size, a U32 named size at offset 0",
          "declare %s as uint32_t, and describe it as a U32 at offset 0"},
         {"%s begins the definition's own struct, and is not of the kind `u32`",
          "write %s as `member size u32 none - - -`, and let the `struct` line above say `sized` and how many members "
          "its first shape holds, the context among them"}},
    [FAULT_OPERATION_NAMED_AS_MEMBER] =
        {DUPLICATE,
         {"%s repeats the name of a member of the definition's struct",
          "give %s a name no member of the definition's struct has"},
         {"%s has the name of a member of the definition's own struct", "give %s a name no member of that struct has"}},
    [FAULT_OPERATION_OVER_MEMBER] =
        {INVALID,
         {"%s overlaps a data member of the definition's struct",
          "set %s to offsetof the operation's own function pointer"},
         {NULL, NULL}},
    [FAULT_OPERATION_OVER_OPERATION] =
        {INVALID,
         {"%s overlaps an operation listed before it", "set %s to offsetof the operation's own function pointer"},
         {NULL, NULL}},
    [FAULT_INPUT_KIND] =
        {INVALID,
         {"%s is a kind an input does not take",
          "describe the input in %s as the context, a scalar, a text, texts, bytes, a pointer, an array, a handle "
          "or a definition"},
         {"%s is a kind an input does not have",
          "write `context`, `u32`, `u64`, `i64`, `f64`, `size`, `text`, `texts`, `bytes`, `pointer`, `array`, "
          "`handle` or `definition` as %s"}},
    [FAULT_ANSWER_KIND] =
        {INVALID,
         {"%s is a kind an answer does not take",
          "describe the answer in %s as a scalar, a text, a pointer to a struct, a value tree, a handle or a "
          "definition"},
         {"%s is a kind an answer does not have",
          "write `u32`, `u64`, `i64`, `f64`, `size`, `text`, `pointer`, `value`, `handle` or `definition` as %s"}},
    [FAULT_ANSWER_POINTER_ELEMENT] =
        {INVALID,
         {"%s is VALUE on a pointer answer, where an answer tree is a VALUE",
          "describe the answer as a VALUE, and %s as NONE"},
         {"%s is `value` on an answer of kind `pointer`, where an answered tree has the kind `value` itself",
          "write `value` as the answer's kind, and `none` as %s"}},
    [FAULT_REFUSAL_FORM] =
        {INVALID,
         {"%s is not a POINTER of STRUCT, the one form a refusal takes",
          "describe the refusal in %s as a POINTER of STRUCT"},
         {"%s and its element are not `pointer` and `struct`, the one form a refusal has",
          "write `pointer` as %s, and `struct` as its element"}},
    [FAULT_RELEASE_OF_NOTHING_OWNED] =
        {INVALID,
         {"%s names a release for a scalar or a text answer, which owns nothing", "set %s to NULL"},
         {"%s names a release for an answer that is a number or a text, which owns nothing", "write `-` as %s"}},
    [FAULT_REFUSAL_WITHOUT_DETAIL] =
        {INVALID,
         {"%s names a struct carrying no TEXT member named detail",
          "name in %s a refusal struct carrying `detail` and `fix` texts"},
         {"%s names a struct without a member `detail` of kind `text`",
          "write a struct with the members `detail` and `fix` of kind `text` as %s"}},
    [FAULT_REFUSAL_WITHOUT_FIX] =
        {INVALID,
         {"%s names a struct carrying no TEXT member named fix",
          "name in %s a refusal struct carrying `detail` and `fix` texts"},
         {"%s names a struct without a member `fix` of kind `text`",
          "write a struct with the members `detail` and `fix` of kind `text` as %s"}},
    [FAULT_CONTEXT_NOT_FIRST] =
        {INVALID,
         {"%s is CONTEXT past the first parameter, the one the context is", "describe %s by the kind of what it is"},
         {"%s is `context` past the first parameter, the one the context is", "write the kind of what it is as %s"}},
    [FAULT_CONTEXT_ROLE] =
        {INVALID,
         {"%s is not INPUT on the context, which every operation is handed", "set %s to INPUT"},
         {"%s is not `input`, and the context is handed in", "write `input` as %s"}},
    [FAULT_NO_PARAMETER] =
        {INVALID,
         {"%s is empty, where every operation takes the context first", "describe the context as the first of %s"},
         {"%s takes no parameter, where every operation takes the context first",
          "write `parameter context context input none - - -` as the first line below %s"}},
    [FAULT_FIRST_IS_NO_CONTEXT] =
        {INVALID,
         {"%s is not CONTEXT, which every operation takes first",
          "describe the context as the operation's first parameter, so %s is CONTEXT"},
         {"%s is not `context`, which every operation takes first",
          "let `parameter context context input none - - -` be the first parameter of the operation, before the "
          "one with %s"}},
    [FAULT_CONTEXT_OF_OTHER_KIND] =
        {INVALID,
         {"%s is not CONTEXT, which every operation takes first", "set %s to CONTEXT, and declare it as void *"},
         {"%s is not `context`, which every operation takes first",
          "write `context` as %s, so its line is `parameter context context input none - - -`"}},
    [FAULT_REFUSAL_NOT_LAST] =
        {INVALID,
         {"%s is a REFUSAL before the operation's last parameter",
          "take the one refusal last, so no parameter follows %s"},
         {"%s is `refusal` before the operation's last parameter",
          "write the one refusal last, so no parameter follows the one with %s"}},
    [FAULT_RELEASE_PARAMETERS] =
        {INVALID,
         {"%s is not two parameters, where a release takes the context and the one thing it frees",
          "describe %s as the context and the one thing the release frees"},
         {"%s answers `nothing`, which makes it a release, and does not take two parameters, the context and the "
          "one thing it frees",
          "give %s those two parameters, or let it answer `status`"}},
    [FAULT_RELEASE_TAKES_DEFINITION] =
        {INVALID,
         {"%s is DEFINITION in a release, which frees nothing a definition is",
          "describe the release in %s as freeing an answer, a refusal or a handle"},
         {"%s is `definition` in a release, and a definition is never freed",
          "write the kind of the answer, the refusal or the handle the release frees as %s"}},
    [FAULT_OPERATION_UNKNOWN] =
        {INVALID,
         {"%s names an operation the description does not hold",
          "name in %s an operation as the description's operations list it"},
         {"%s names an operation its definition does not hold", "name in %s an operation of the same definition"}},
    [FAULT_BLOCKING_RELEASE] =
        {INVALID,
         {"%s names a release, which never blocks",
          "name in %s an operation answering a status, or take the release out of it"},
         {"%s stands below a release, which never blocks", "remove %s, or let the operation answer `status`"}},
    [FAULT_BORROWING_RELEASE] =
        {INVALID,
         {"%s names a release, which is handed no definition",
          "name in %s an operation answering a status, or take the release out of it"},
         {"%s stands below a release, which is handed no definition",
          "remove %s, or let the operation answer `status`"}},
    [FAULT_BORROWS_NOTHING] =
        {INVALID,
         {"%s names an operation handed no definition",
          "name in %s an operation taking a DEFINITION input, directly or in a struct an input points at"},
         {"%s stands below an operation handed no definition",
          "remove %s, or give the operation an input of kind `definition`, itself or in a struct an input points at"}},
    [FAULT_REFUSAL_REACHES_DEFINITION] =
        {INVALID,
         {"%s names a refusal struct reaching a definition or a description, which nothing could keep alive once "
          "the refusal is released",
          "carry in the struct %s names texts and scalars, never a definition"},
         {"%s names a struct reaching a definition or a description, which nothing could keep alive once the "
          "refusal is released",
          "carry texts and numbers in the struct written as %s, never a definition"}},
    [FAULT_INPUT_NOT_COPIABLE] =
        {INVALID,
         {"%s names an operation taking an input no copy can fill, which would hand a running call's holdings to a "
          "second call",
          "take in the operation %s names only scalars, TEXTs and POINTERs to structs of them, no struct reaching "
          "itself"},
         {"%s stands below an operation taking an input no copy can fill, which would hand a running call's "
          "holdings to a second call",
          "let the operation with %s take only numbers, texts and pointers to structs of them, no struct reaching "
          "itself"}},
    [FAULT_INPUT_REACHED_TWICE] =
        {INVALID,
         {"%s points at a struct the cancelling operation's inputs reach already, and a cancel's inputs reach each "
          "struct once",
          "point %s at a struct no other input or member of the cancelling operation reaches"},
         {"%s names a struct the cancelling operation's inputs reach already, and a cancel's inputs reach each "
          "struct once",
          "write a struct no other input or member of the cancelling operation reaches as %s"}},
    [FAULT_INPUT_TOO_DEEP] =
        {INVALID,
         {"%s points at a struct deeper below the cancelling operation's inputs than a cancel copies",
          "point %s at a struct that lies less deep, or take what it holds as an input of its own"},
         {"%s names a struct deeper below the cancelling operation's inputs than a cancel copies",
          "write a struct that lies less deep as %s, or take what it holds as an input of its own"}},
    [FAULT_CANCELLING_RELEASE] =
        {INVALID,
         {"%s names a release, which cancels nothing", "name in %s an operation answering a status"},
         {"%s stands below a release, which cancels nothing", "move %s below an operation answering `status`"}},
    [FAULT_CANCELLING_BLOCKS] =
        {INVALID,
         {"%s names a blocking operation, and a drop runs a cancel without waiting",
          "name in %s an operation that answers without waiting, or take it out of `blocking`"},
         {"%s stands below an operation that blocks, and a cancel is run without waiting",
          "move %s below an operation that answers without waiting, or remove the `blocks` line above it"}},
    [FAULT_CANCELLED_RELEASE] =
        {INVALID,
         {"%s names a release, which is never a running call", "name in %s an operation answering a status"},
         {"%s names a release, which is never a running call", "name in %s an operation answering `status`"}},
    [FAULT_CANCELS_ITSELF] =
        {INVALID,
         {"%s names the cancelling operation, and an operation never cancels itself",
          "name in %s an operation other than the cancelling one"},
         {"%s names the operation it stands below, and an operation never cancels itself",
          "name in %s another operation"}},
    [FAULT_CANCELS_TWO] =
        {DUPLICATE,
         {"%s names an operation another cancel names, and an operation cancels at most one",
          "give the operation %s names one cancel"},
         {NULL, NULL}},
    [FAULT_CANCELLED_TWICE] =
        {DUPLICATE,
         {"%s names an operation another cancel cancels, and a running call is cancelled by one operation at most",
          "cancel the operation %s names by one operation"},
         {"%s names an operation another one cancels, and a running call is cancelled by one operation at most",
          "remove %s, or the one that cancels the same operation"}},
    [FAULT_FILLS_NOTHING] =
        {INVALID,
         {"%s names no scalar or TEXT the cancelling operation takes",
          "name in %s an input of the cancelling operation, then a member of each struct an input points at, ending "
          "at a scalar or a TEXT that is no leading `size`"},
         {"%s leads to no number and no text the cancelling operation takes",
          "write in place of %s an input of the cancelling operation, then a member of each struct an input points "
          "at, ending at a number or a text that is no leading `size`"}},
    [FAULT_FILLED_TWICE] =
        {DUPLICATE,
         {"%s names an input another copy fills", "fill each input once, so %s names it alone"},
         {"%s leads to an input another copy fills", "fill each input once, so one `copy` line begins with %s"}},
    [FAULT_COPIES_NOTHING] =
        {INVALID,
         {"%s names no scalar or TEXT the cancelled operation takes",
          "name in %s an input of the cancelled operation, then a member of each struct an input points at, ending "
          "at a scalar or a TEXT that is no leading `size`"},
         {"%s leads to no number and no text the cancelled operation takes",
          "write in place of %s an input of the cancelled operation, then a member of each struct an input points "
          "at, ending at a number or a text that is no leading `size`"}},
    [FAULT_COPIES_OTHER_KIND] =
        {INVALID,
         {"%s names an input of another kind or type than the one it fills",
          "name in %s an input of the kind, and for a U32 the type, its `to` names"},
         {"%s leads to an input of another kind or type than the one it fills",
          "write in place of %s an input of the same kind, and for a `u32` of the same type, as the one before it "
          "in the line"}},
    [FAULT_LEFT_UNCOPIED] =
        {INVALID,
         {"%s leaves a scalar or TEXT of the cancelling operation uncopied",
          "name in %s a copy for every scalar and TEXT the cancelling operation takes"},
         {"%s leaves a number or a text of the cancelling operation uncopied",
          "write below %s a `copy` line for every number and text the cancelling operation takes"}},
    [FAULT_NESTS_ITSELF] =
        {INVALID,
         {"%s is a description that holds it, so it nests itself",
          "point %s at the description of another definition, never at one holding it"},
         {NULL, NULL}},
    [FAULT_NESTS_TOO_DEEP] =
        {INVALID,
         {"%s nests deeper than WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT", "nest %s no deeper than the limit"},
         {NULL, NULL}},
    [FAULT_DEFINITION_WITHOUT_STRUCT] =
        {INVALID,
         {"%s names a struct the description does not hold", "add the definition's struct to the description's types"},
         {"%s has no struct of its own name", "add a `struct` line with that name below %s"}},
};

const described_fault *description_fault_told(description_fault fault) {
    return &FAULTS[fault];
}
