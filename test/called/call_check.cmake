# -DTOOL=<weivel-library> -DLIBRARY=<the built called library> -DCALLED=<test/called> -DWORK=<scratch directory>
#
# Calls the called library as its author does, for callers of three ages. Then runs it with each fault the library can
# show and each fault a file of calls can have, and holds every one to the words it is told in.

cmake_minimum_required(VERSION 3.15)
file(MAKE_DIRECTORY ${WORK})
file(READ ${CALLED}/called.calls calls)
string(REPLACE "\r" "" calls "${calls}")

function(run_calls name fault file wanted_code wanted_words)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env CALLED_FAULT=${fault} ${TOOL} call ${ARGN} ${CALLED}/library.json
            ${LIBRARY} ${file}
        RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
    string(FIND "${printed}${errors}" "${wanted_words}" found)
    if(NOT code MATCHES "^(${wanted_code})$" OR found EQUAL -1)
        message(SEND_ERROR "${name}: exit ${code}, wanted ${wanted_code}; said \"${printed}${errors}\", "
            "wanted \"${wanted_words}\"")
    endif()
endfunction()

run_calls("the library as it is" "" ${CALLED}/called.calls 0 "16 calls, 0 lines with a fault")
run_calls("an older caller" "" ${CALLED}/called.calls 0 "2 lines skipped" --caller older)
run_calls("a newer caller" "" ${CALLED}/called.calls 0 "16 calls, 0 lines with a fault" --caller newer)
run_calls("no such age" "" ${CALLED}/called.calls 2 "usage" --caller ancient)
run_calls("no such file" "" ${WORK}/missing.calls 2 "cannot be read")
run_calls("what is not compared" "" ${CALLED}/called.calls 0 "never compared: called.shelves shelve `answer.pages`")

# A fault of the library, seen by the file as it stands.
run_calls("an answer past the size" writes-past-the-size ${CALLED}/called.calls 1
    "`answer` was written past the `size` the caller set" --caller older)
run_calls("a size changed" changes-the-size ${CALLED}/called.calls 1 "which is the caller's")
run_calls("a refused answer filled" fills-a-refused-answer ${CALLED}/called.calls 1
    "`answer` was filled, and an answer is filled on ok alone")
run_calls("a release that does nothing" frees-nothing ${CALLED}/called.calls 1 "`release_shelved` left the struct filled")
run_calls("a size too small in an answer" says-a-small-size ${CALLED}/called.calls 1
    "`answer.book` states a `size` of 0, and its first shape ends at")
run_calls("a count too far" counts-too-far ${CALLED}/called.calls 1 "`answer.book.places` holds")
run_calls("a count too far no line names" counts-too-far-unnamed ${CALLED}/called.calls 1
    "`authors` counts more items than any memory holds")
run_calls("a handle not given" answers-no-shelf ${CALLED}/called.calls 1
    "line 10: called.shelves living: `$opened` was not given by its line, so nothing was called")
run_calls("an end of the program" ends-the-program ${CALLED}/called.calls 1
    "line 25: called.shelves later: the library ended the program, with the code 9")
run_calls("a call that never comes back" never-comes-back ${CALLED}/called.calls 1
    "line 25: called.shelves later: nothing came back for 1 seconds" --wait 1)
run_calls("an end that says all is well" exits-well ${CALLED}/called.calls 1
    "line 25: called.shelves later: the library ended the program, with the code 0")
run_calls("an end with a number of the tool" exits-as-the-tool-did ${CALLED}/called.calls 1
    "line 25: called.shelves later: the library ended the program, with the code 100")
run_calls("a library that names a line" prints-a-line ${CALLED}/called.calls 1
    "line 25: called.shelves later: the library ended the program")
run_calls("what the library printed" prints-a-line ${CALLED}/called.calls 1
    "The library printed:\nline 9: called.shelves shelve: printed by the library")
run_calls("output without end" prints-without-end ${CALLED}/called.calls 1
    "line 25: called.shelves later: nothing came back for 1 seconds" --wait 1)
run_calls("much output" prints-without-end ${CALLED}/called.calls 1 "bytes, which end with:" --wait 1)
run_calls("no such wait" "" ${CALLED}/called.calls 2 "usage" --wait never)

# The file with one line more at its end, which is wrong. Codes: 1 the library answers otherwise, 2 the file is refused.
function(run_line name line wanted_code wanted_words)
    file(WRITE ${WORK}/${wanted_code}.calls "${calls}${line}\n")
    run_calls("${name}" "" ${WORK}/${wanted_code}.calls ${wanted_code} "${wanted_words}")
endfunction()

run_line("another number" "called.shelves later {} ok {\"answer\": 12}" 1 "`answer` is 11, and 12 was expected")
run_line("another status" "called.shelves shelve {\"book\": {}} ok" 1
    "answered refused, and ok was expected: the book weighs nothing")
string(REPLACE "weivel-calls 1" "weivel-calls 2" second "${calls}")
set(unknown "called.shelves shelve {\"book\": {}} outcome-unknown")
file(WRITE ${WORK}/second.calls "${second}")
run_calls("the second form" "" ${WORK}/second.calls 0 "16 calls, 0 lines with a fault")
file(WRITE ${WORK}/second.calls "${second}${unknown}\n")
run_calls("a status of a call that may have run" "" ${WORK}/second.calls 1
    "answered refused, and outcome-unknown was expected")
run_line("a status of the second form in the first" "${unknown}" 2 "needs `weivel-calls 2`")
run_line("another text" "called.shelves echo {\"value\": \"one\"} ok {\"answer\": \"two\"}" 1
    "`answer` is \"one\", and \"two\" was expected")
run_line("another entry" "called.shelves echo {\"value\": {\"a\": 1}} ok {\"answer\": {\"b\": 1}}" 1
    "`answer.b` is missing")
run_line("another length" "called.shelves shelve {\"book\": {\"weight\": 1, \"authors\": [\"a\"]}} ok {\"answer\": {\"book\": {\"authors\": []}}}"
    1 "`answer.book.authors` holds 1 items, and 0 were expected")
run_line("another enum" "called.shelves shelve {\"book\": {\"weight\": 1, \"place\": {\"colour\": 1}}} ok {\"answer\": {\"book\": {\"place\": {\"colour\": 2}}}}"
    1 "is CALLED_RED, and CALLED_BLUE was expected")
run_line("another byte" "called.shelves shelve {\"book\": {\"weight\": 1, \"cover\": [1]}} ok {\"answer\": {\"book\": {\"cover\": [2]}}}"
    1 "`answer.book.cover[0]` is 1, and 2 was expected")

run_line("no such contract" "called.none x {} ok" 2 "names no contract of the library")
run_line("plugins' contract" "called.heard hear {} ok" 2 "plugins provide the contract")
run_line("no such operation" "called.shelves none {} ok" 2 "names no operation of its table")
run_line("no such input" "called.shelves later {\"x\": 1} ok" 2 "`x` is no name that can stand there")
run_line("an input left out" "called.shelves echo {} ok" 2 "`value` is an input the line does not give")
run_line("a size given" "called.shelves shelve {\"book\": {\"size\": 1}} ok" 2 "`book.size` is filled by itself")
run_line("a count given" "called.shelves shelve {\"book\": {\"author_count\": 1}} ok" 2 "is filled by itself")
run_line("a number no longer exact" "called.shelves shelve {\"book\": {\"place\": {\"row\": 9007199254740994}}} ok" 2
    "is past 2^53")
run_line("a number out of range" "called.shelves shelve {\"book\": {\"place\": {\"colour\": -1}}} ok" 2
    "is not a number its kind holds")
run_line("no such entry" "called.shelves shelve {\"book\": {\"place\": {\"colour\": \"GREEN\"}}} ok" 2
    "names no entry of its enum")
run_line("a name nobody gives" "called.shelves living {\"shelf\": \"$never\"} ok" 2 "uses a name no line before it gives")
run_line("a name released" "called.shelves living {\"shelf\": \"$opened\"} ok" 2
    "uses a name after the line that released it")
run_line("a name given twice" "called.shelves open {} ok {\"shelf\": \"$held\"}" 2 "gives a name that is given already")
run_line("a handle called" "$held later {} ok" 2 "hand the handle in as its input")
run_line("a name of another type" "called.shelves living {\"shelf\": \"$reader\"} ok" 2 "stands for something else")
run_line("an answer on none" "called.shelves echo {\"value\": {\"$none\": true}} none {\"answer\": 1}" 2
    "expects what its status leaves unfilled")
run_line("a release called" "called.shelves release_shelved {} nothing" 2 "is called by itself")
run_line("a table that is asked" "called.shelves judge {\"judge\": [{\"ask\": {}}]} ok" 2 "has answers of its own")
run_line("called and uncalled" "uncalled called.shelves later \"no\"" 2 "is said not to be called")
run_line("uncalled without a reason" "uncalled called.shelves later" 2 "says no reason")
run_line("no status" "called.shelves later {} fine" 2 "says no status")
run_line("two calls in a line" "called.shelves later {} ok {} x" 2 "goes on after its end")
run_line("no JSON" "called.shelves later {\"a\" 1} ok" 2 "line 26 ")

string(REPLACE "called.shelves later {} ok {\"answer\": 11}\n" "" without "${calls}")
file(WRITE ${WORK}/without.calls "${without}")
run_calls("an operation never called" "" ${WORK}/without.calls 1 "called.shelves later was never called")
file(WRITE ${WORK}/without.calls "${without}called.shelves later {} ok\n")
run_calls("an answer never compared" "" ${WORK}/without.calls 1 "no line that ends `ok` compares it")

set(excused "weivel-calls 1\n")
foreach(operation open living read echo judge release_shelf release_tree later)
    string(APPEND excused "uncalled called.shelves ${operation} \"not here\"\n")
endforeach()
file(WRITE ${WORK}/empty.calls "${excused}called.shelves shelve {\"book\": {}} refused\n"
    "called.shelves shelve {\"book\": {\"weight\": 1}} ok {\"answer\": {}}\n")
run_calls("an answer named and not compared" "" ${WORK}/empty.calls 1
    "called.shelves shelve answers something, and no line that ends `ok` compares it")
file(WRITE ${WORK}/none.calls "${excused}uncalled called.shelves shelve \"not here\"\n"
    "uncalled called.shelves release_shelved \"not here\"\nuncalled called.shelves release_refusal \"not here\"\n")
run_calls("everything left out" "" ${WORK}/none.calls 1 "no line calls anything")
file(WRITE ${WORK}/none.calls "weivel-calls 1\n")
run_calls("no call at all" "" ${WORK}/none.calls 1 "no line calls anything")
string(REPLACE "weivel-calls 1" "weivel-calls 3" newer "${calls}")
file(WRITE ${WORK}/newer.calls "${newer}")
run_calls("a newer form" "" ${WORK}/newer.calls 2 "a form this program does not know")
file(WRITE ${WORK}/newer.calls "called.shelves later {} ok\n")
run_calls("no first line" "" ${WORK}/newer.calls 2 "is not `weivel-calls 2`")
