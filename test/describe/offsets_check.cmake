# -DCOMPARE=<compare_offsets.cmake> -DPROGRAM=<a program weivel-describe --offsets wrote> -DLIBRARY=<weivel-library>
# -DTEXT=<the text it was written from> -DWORK=<scratch directory>
#
# The comparison of offsets fails when the text says a member is wider than the header does.
cmake_minimum_required(VERSION 3.15)
file(READ ${TEXT} text)
string(REPLACE "  member flags u32 " "  member flags u64 " changed "${text}")
if(changed STREQUAL text)
    message(FATAL_ERROR "${TEXT} holds no member `flags` to widen")
endif()
file(WRITE ${WORK}/widened.contracts "${changed}")
execute_process(COMMAND ${CMAKE_COMMAND} -DPROGRAM=${PROGRAM} -DLIBRARY=${LIBRARY} -DTEXT=${WORK}/widened.contracts
        -P ${COMPARE}
    RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
if(code STREQUAL "0")
    message(FATAL_ERROR "a text laid out otherwise than its header was accepted")
endif()
string(FIND "${errors}" "the text lays out otherwise than the compiler" found)
if(found EQUAL -1)
    message(FATAL_ERROR "expected the differing lines, got: ${errors}")
endif()
