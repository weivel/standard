# -DTOOL=<weivel-library> -DTEXT=<test/carried/carried.contracts> -DDECLARATION=<library.json> -DLIBRARY=<the built library>
# -DDOC=<docs/structs.md> -DPOINTER=<bytes of a pointer>
#
# What `weivel-library layout` prints is what docs/structs.md shows an author, whole on a 64-bit machine and without its
# sizes and offsets elsewhere; a text and the library carrying it are laid out alike; and `text` prints what is carried.

cmake_minimum_required(VERSION 3.15)
function(run_tool out)
    execute_process(COMMAND ${TOOL} ${ARGN} RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
    if(NOT code STREQUAL "0")
        message(FATAL_ERROR "${ARGN} exited ${code}: ${errors}")
    endif()
    string(REPLACE "\r" "" printed "${printed}")
    set(${out} "${printed}" PARENT_SCOPE)
endfunction()

run_tool(standards layout)
file(READ ${DOC} doc)
string(REPLACE "\r" "" doc "${doc}")
string(REGEX MATCH "```text\n([^`]*)```" block "${doc}")
set(shown "${CMAKE_MATCH_1}")
if(NOT POINTER EQUAL 8)
    foreach(text shown standards)
        string(REGEX REPLACE "(struct [a-z_]+|member [a-z_]+ [a-z_]+ [a-z0-9]+) [0-9 ]+\n" "\\1\n" ${text} "${${text}}")
    endforeach()
endif()
if(NOT shown STREQUAL standards)
    message(FATAL_ERROR "${DOC} shows another layout than weivel-library prints, which is:\n${standards}")
endif()

run_tool(of_text layout ${TEXT})
run_tool(of_library layout ${DECLARATION} ${LIBRARY})
if(NOT of_text STREQUAL of_library)
    message(FATAL_ERROR "the text and the library carrying it are laid out differently")
endif()
foreach(line "contract carried.counter" "member carried_counter size u32 0 4" "operation carried_counter clear "
        "definition weivel_standard_config")
    string(FIND "${of_text}" "${line}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "the layout holds no line `${line}`:\n${of_text}")
    endif()
endforeach()

run_tool(carried text ${DECLARATION} ${LIBRARY})
file(READ ${TEXT} text)
string(REPLACE "\r" "" text "${text}")
if(NOT carried STREQUAL text)
    message(FATAL_ERROR "`weivel-library text` printed another text than the library carries")
endif()
run_tool(header header ${TEXT})
string(FIND "${header}" "typedef struct carried_counter {" found)
if(found EQUAL -1)
    message(FATAL_ERROR "the header declares no carried_counter:\n${header}")
endif()
