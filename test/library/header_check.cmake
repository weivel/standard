# -DTOOL=<weivel-library> -DDESCRIBE=<weivel-describe> -DBESIDE=<test/beside> -DWORK=<scratch directory>
#
# Makes a header of contracts whose types a header of the project declares, reads both back as the text they came from,
# and holds each way of asking wrongly to its exit and words.

cmake_minimum_required(VERSION 3.15)
file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK})
set(text ${BESIDE}/orchard.contracts)

function(run_header name wanted_code wanted_words)
    execute_process(COMMAND ${TOOL} header ${ARGN}
        RESULT_VARIABLE code OUTPUT_FILE ${WORK}/made.h ERROR_VARIABLE errors)
    file(READ ${WORK}/made.h printed)
    string(FIND "${printed}${errors}" "${wanted_words}" found)
    if(NOT code STREQUAL wanted_code OR found EQUAL -1)
        message(SEND_ERROR "${name}: exit ${code}, wanted ${wanted_code}; said \"${printed}${errors}\", "
            "wanted \"${wanted_words}\"")
    endif()
endfunction()

run_header("no declaration" 2 "usage" --from orchard.h orchard_refusal)
run_header("an option without its type" 2 "usage" --from orchard.h)
run_header("an unknown option" 2 "usage" --include orchard.h orchard_refusal ${text})
run_header("a second status" 2 "usage" --status orchard.h orchard_status --status orchard.h other_status ${text})
run_header("a type no contract names" 1 "no contract names a type `orchard_pear`" --from orchard.h orchard_pear ${text})
run_header("no other header" 0 "#include \"weivel/core.h\"" ${text})

run_header("types of the project's header" 0 "#include \"orchard.h\"" --from orchard.h orchard_refusal
    --from orchard.h orchard_fruit --from orchard.h orchard_ladder --from orchard.h orchard_ripeness
    --from orchard.h orchard_ear --status orchard.h orchard_status ${text})
execute_process(COMMAND ${DESCRIBE} --text ${WORK}/back.contracts --contract orchard.picking
        --definition orchard_picking --answered-by orchard_picking_table --status orchard_status
        --refusal orchard_refusal ${BESIDE}/orchard.h ${WORK}/made.h
    RESULT_VARIABLE code ERROR_VARIABLE errors)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "the two headers are not read back: ${errors}")
endif()
file(READ ${text} wanted)
file(READ ${WORK}/back.contracts back)
string(REPLACE "\r" "" wanted "${wanted}")
if(NOT back STREQUAL wanted)
    message(FATAL_ERROR "the two headers say another text:\n${back}")
endif()
