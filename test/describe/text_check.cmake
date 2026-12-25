# -DSCENARIO=<written|joined|unchanged|refused|usage> -DDESCRIBE=<weivel-describe> -DFIXTURES=<test/describe>
# -DWORK=<scratch directory>
#
# Runs weivel-describe for texts as an author's build does. written: a contract nesting another library's is written from
# its header and that library's text. joined: two texts are put together in the order given. unchanged: a second run
# leaves the text untouched, its modification time included. refused: a fault exits 1, is printed, and leaves no text an
# earlier run wrote. usage: a call missing an option, or mixing the texts' options with the sources', exits 2.

cmake_minimum_required(VERSION 3.15)
file(REMOVE_RECURSE ${WORK}/${SCENARIO})
file(MAKE_DIRECTORY ${WORK}/${SCENARIO})
set(remote ${WORK}/${SCENARIO}/remote.txt)
set(lender ${WORK}/${SCENARIO}/lender.txt)
set(whole ${WORK}/${SCENARIO}/whole.txt)

function(run_describe wanted_code wanted_words)
    execute_process(COMMAND ${DESCRIBE} ${ARGN} WORKING_DIRECTORY ${FIXTURES}
        RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
    if(NOT code STREQUAL wanted_code)
        message(FATAL_ERROR "expected exit ${wanted_code}, got ${code}: ${errors}")
    endif()
    string(FIND "${errors}" "${wanted_words}" found)
    if(found EQUAL -1 AND NOT wanted_words STREQUAL "")
        message(FATAL_ERROR "expected \"${wanted_words}\", got: ${errors}")
    endif()
endfunction()

set(describe_remote --text ${remote} --contract probe.remote --definition probe_remote --provided-by-plugins
    nested_remote.h)
set(describe_lender --text ${lender} --contract probe.lender --definition probe_lender
    --answered-by probe_lender_definition --text-of ${remote} nested_remote.h nested.h)

function(expect_text path)
    file(READ ${path} written)
    foreach(line IN LISTS ARGN)
        string(FIND "${written}" "${line}\n" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "${path} holds no line `${line}`:\n${written}")
        endif()
    endforeach()
endfunction()

run_describe(0 "" ${describe_remote})
if(SCENARIO STREQUAL "written")
    run_describe(0 "" ${describe_lender})
    expect_text(${lender} "weivel-contracts 1" "contract probe.lender 1" "  answered-by probe_lender_definition"
        "definition probe_remote 1" "  of probe.remote 1" "  blocks" "end 34")
elseif(SCENARIO STREQUAL "joined")
    run_describe(0 "" ${describe_lender})
    run_describe(0 "" --join ${whole} ${lender} ${remote})
    expect_text(${whole} "contract probe.lender 1" "  of probe.remote 1" "contract probe.remote 1"
        "  provided-by-plugins")
    file(READ ${whole} written)
    string(FIND "${written}" "contract probe.lender" first)
    string(FIND "${written}" "contract probe.remote" second)
    if(first GREATER second)
        message(FATAL_ERROR "the texts were not joined in the order given")
    endif()
    run_describe(1 "`probe.remote`, which was given before it" --join ${whole} ${remote} ${remote})
    if(EXISTS ${whole})
        message(FATAL_ERROR "a refused join left ${whole} behind")
    endif()
elseif(SCENARIO STREQUAL "unchanged")
    file(TIMESTAMP ${remote} first "%s" UTC)
    execute_process(COMMAND ${CMAKE_COMMAND} -E sleep 1.5)
    run_describe(0 "" ${describe_remote})
    file(TIMESTAMP ${remote} second "%s" UTC)
    if(NOT first STREQUAL second)
        message(FATAL_ERROR "describing an unchanged header rewrote ${remote}")
    endif()
elseif(SCENARIO STREQUAL "refused")
    file(WRITE ${lender} "left by an earlier run\n")
    run_describe(1 "nested_remote.h:16: `probe_remote` is a contract of its own" --text ${lender} --contract probe.lender
        --definition probe_lender --provided-by-plugins nested_remote.h nested.h)
    if(EXISTS ${lender})
        message(FATAL_ERROR "a refused header left ${lender} behind")
    endif()
    run_describe(1 "missing.txt: it cannot be read" --text ${lender} --contract probe.lender --definition probe_lender
        --provided-by-plugins --text-of missing.txt nested_remote.h nested.h)
    run_describe(1 "nested.h: line 1 is not" --join ${whole} nested.h)
elseif(SCENARIO STREQUAL "usage")
    run_describe(2 "--contract and --definition are required" --text ${lender} --definition probe_lender nested.h)
    run_describe(2 "exactly one of" --text ${lender} --contract a.b --definition probe_lender nested.h)
    run_describe(2 "exactly one of" --text ${lender} --contract a.b --definition probe_lender --made-at-run-time
        --provided-by-plugins nested.h)
    run_describe(2 "no header was named" --text ${lender} --contract a.b --definition probe_lender --made-at-run-time)
    run_describe(2 "is not one" --text ${lender} --contract a.b --definition probe_lender --made-at-run-time
        --symbol probe nested.h)
    run_describe(2 "is missing its value" --text ${lender} nested.h --contract)
    run_describe(2 "no text was named" --join ${whole})
    if(EXISTS ${lender} OR EXISTS ${whole})
        message(FATAL_ERROR "a call refused for its usage wrote a text")
    endif()
else()
    message(FATAL_ERROR "no scenario ${SCENARIO}")
endif()
