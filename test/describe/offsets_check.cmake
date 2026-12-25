# -DCOMPARE=<compare_offsets.cmake> -DPROGRAM=<a program weivel-describe --offsets wrote> -DLIBRARY=<weivel-library>
# -DTEXT=<the text it was written from> -DWORK=<scratch directory>
#
# The comparison with the compiler fails when the text says a member is wider, or an entry of an enum another number, than
# the header does.
cmake_minimum_required(VERSION 3.15)
file(READ ${TEXT} text)
function(finds_a_difference from to wanted_words)
    string(REPLACE "${from}" "${to}" changed "${text}")
    if(changed STREQUAL text)
        message(FATAL_ERROR "${TEXT} holds no `${from}`")
    endif()
    file(WRITE ${WORK}/changed.contracts "${changed}")
    execute_process(COMMAND ${CMAKE_COMMAND} -DPROGRAM=${PROGRAM} -DLIBRARY=${LIBRARY} -DTEXT=${WORK}/changed.contracts
            -P ${COMPARE}
        RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
    string(FIND "${errors}" "${wanted_words}" found)
    if(code STREQUAL "0" OR found EQUAL -1)
        message(SEND_ERROR "`${to}`: exit ${code}, wanted \"${wanted_words}\", got: ${errors}")
    endif()
endfunction()

finds_a_difference("  member flags u32 " "  member flags u64 " "member described_sample flags")
finds_a_difference("  entry DESCRIBED_TIER_HIGH 7\n" "  entry DESCRIBED_TIER_HIGH 6\n"
    "entry described_tier DESCRIBED_TIER_HIGH 7")
