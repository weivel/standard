# -DTOOL=<weivel-library> -DLIBRARY=<the built carried library> -DCARRIED=<test/carried> -DWORK=<scratch directory>
#
# Checks the carried library as an author does, then once with each fault, planted in its declaration or in the text it
# is given to carry, and holds each to the words of its refusal.

cmake_minimum_required(VERSION 3.15)
file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK})
get_filename_component(library_name ${LIBRARY} NAME)
file(COPY ${LIBRARY} DESTINATION ${WORK})
file(READ ${CARRIED}/library.json declaration)
file(READ ${CARRIED}/carried.contracts text)
string(REPLACE "\r" "" text "${text}")

function(run_check name wanted_code wanted_words)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env CARRIED_TEXT=${WORK}/given.txt ${TOOL} check ${ARGN}
        RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
    string(FIND "${printed}${errors}" "${wanted_words}" found)
    if(NOT code STREQUAL wanted_code OR found EQUAL -1)
        message(SEND_ERROR "${name}: exit ${code}, wanted ${wanted_code}; said \"${printed}${errors}\", "
            "wanted \"${wanted_words}\"")
    endif()
endfunction()

function(replaced out from to)
    string(REPLACE "${from}" "${to}" changed "${${out}}")
    if(changed STREQUAL "${${out}}")
        message(FATAL_ERROR "nothing holds `${from}`")
    endif()
    set(${out} "${changed}" PARENT_SCOPE)
endfunction()

# The declaration with one change, beside the library as it was built.
function(refuses_declared name from to wanted_words)
    replaced(declaration "${from}" "${to}")
    file(WRITE ${WORK}/library.json "${declaration}")
    run_check("${name}" 1 "${wanted_words}" ${WORK}/library.json)
endfunction()

# The library carrying its text with one change, the last line counted anew.
function(refuses_carried name from to wanted_words)
    replaced(text "${from}" "${to}")
    string(REGEX REPLACE "\nend [0-9]+\n$" "\n" body "${text}")
    string(REGEX MATCHALL "\n" ends "${body}")
    list(LENGTH ends count)
    file(WRITE ${WORK}/given.txt "${body}end ${count}\n")
    replaced(declaration "carried_contracts" "carried_given_contracts")
    file(WRITE ${WORK}/library.json "${declaration}")
    run_check("${name}" 1 "${wanted_words}" ${WORK}/library.json)
endfunction()

file(WRITE ${WORK}/library.json "${declaration}")
run_check("the library as it is" 0 "3 contracts" ${WORK}/library.json)
run_check("the library named" 0 "3 contracts" ${WORK}/library.json ${LIBRARY})
run_check("no declaration" 1 "cannot be read" ${WORK}/missing.json)
run_check("no argument" 2 "usage")

file(WRITE ${WORK}/bytes.json "{ \"importName\": \"carried\", \"version\": \"1.0.0\", \"release\": \"carried_release\", \"services\": [
    { \"id\": \"carried.echo\", \"revision\": 1,
      \"functions\": [{ \"name\": \"echo\", \"symbol\": \"carried_echo\", \"kind\": \"bytes\" }] }] }")
run_check("a library of bytes functions alone" 0 "it carries no text" ${WORK}/bytes.json)

refuses_declared("a function answering the text that is not there" "carried_contracts" "carried_missing"
    "exports no `carried_missing`")
refuses_declared("a function answering no text" "carried_contracts" "carried_no_contracts" "answers no text")
refuses_declared("another revision" "\"carried.counter\", \"revision\": 2" "\"carried.counter\", \"revision\": 1"
    "states `carried.counter` at revision 1 and the text at 2")
refuses_declared("a contract the text lacks" "{ \"capability\": \"carried.heard\", \"revision\": 1 }"
    "{ \"capability\": \"carried.heard\", \"revision\": 1 }, { \"capability\": \"carried.more\", \"revision\": 1 }"
    "lists `carried.more` and the library's text does not hold it")
refuses_declared("a contract the declaration lacks" "\"contracts\": [{ \"capability\": \"carried.heard\", \"revision\": 1 }],"
    "" "holds `carried.heard` and the declaration does not list it")
refuses_declared("a contract in another list" "\"capability\": \"carried.heard\"" "\"capability\": \"carried.scoped\""
    "lists `carried.scoped`")
refuses_declared("a bytes function that is not there" "\"carried_echo\"" "\"carried_ohce\"" "exports no `carried_ohce`")
refuses_declared("a release that is not there" "\"carried_release\"" "\"carried_esaeler\""
    "exports no `carried_esaeler`")
refuses_declared("a library without a text" "\"describedBy\": \"carried_contracts\"," "" "describedBy")

refuses_carried("a table of another size" "operation carried_counter clear status\n  parameter context context input none - - -\n"
    "" "the table of `carried.counter` is")
refuses_carried("a table's function that is not there" "carried_counter_table" "carried_missing_table"
    "exports no `carried_missing_table`")
refuses_carried("a function answering no table" "carried_counter_table" "carried_no_table" "answers no table")
refuses_carried("a contract under another list" "provided-by-plugins" "made-at-run-time"
    "lists `carried.heard` under `contracts`")
refuses_carried("a marked word of the form" "definition carried_heard 1\n" "definition carried_heard 1\n  ? operation b\n"
    "marks `operation`")
refuses_carried("a copy of the standard's that is another" "  parameter key text input" "  parameter name text input"
    "`weivel.config`")
refuses_carried("a copy of a later revision than the standard has" "of weivel.config 1" "of weivel.config 9"
    "revision 9 of `weivel.config`")

refuses_carried("a copy of the standard's that lost its line" "  of weivel.config 1\n" ""
    "`weivel_standard_config` below `carried.scope` says no contract it was copied from")

# Two contracts whose functions answer one table.
string(REGEX MATCH "contract carried.counter.*\ncontract carried.heard" counter "${text}")
string(REPLACE "\ncontract carried.heard" "" counter "${counter}")
string(REPLACE "contract carried.counter" "contract carried.again" again "${counter}")
string(REPLACE "carried_counter_table" "carried_counter_again" again "${again}")
replaced(declaration "{ \"id\": \"carried.counter\", \"revision\": 2, \"kind\": \"definition\" }"
    "{ \"id\": \"carried.counter\", \"revision\": 2, \"kind\": \"definition\" }, { \"id\": \"carried.again\", \"revision\": 2, \"kind\": \"definition\" }")
refuses_carried("two contracts of one table" "\ncontract carried.heard" "\n${again}\ncontract carried.heard"
    "`carried.counter` and `carried.again` are answered by one table")

# A folder with two libraries, and one with none.
file(READ ${CARRIED}/library.json declaration)
file(WRITE ${WORK}/library.json "${declaration}")
get_filename_component(extension ${library_name} LAST_EXT)
file(COPY ${LIBRARY} DESTINATION ${WORK}/two)
file(RENAME ${WORK}/two/${library_name} ${WORK}/another${extension})
run_check("two libraries beside the declaration" 1 "more than one library" ${WORK}/library.json)
file(REMOVE ${WORK}/another${extension} ${WORK}/${library_name})
run_check("no library beside the declaration" 1 "no library" ${WORK}/library.json)
