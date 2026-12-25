# -DSCENARIO=<scenario> -DSTANDARD=<the standard checkout> -DWORK=<scratch directory> -DGENERATOR=<generator>
#
# Configures test/describe/arguments, which calls the functions of cmake/weivel_describe.cmake with a fault SCENARIO
# names and stand-ins for the targets they require, and expects the configure to be refused with that fault's message.

cmake_minimum_required(VERSION 3.15)

set(origins "needs exactly one of ANSWERED_BY <function>, PROVIDED_BY_PLUGINS and MADE_AT_RUN_TIME")
set(no_origin "weivel_contract(described a.b) ${origins}")
set(two_origins "weivel_contract(described a.b) ${origins}")
set(no_header "weivel_contract(described a.b) needs DEFINITION <struct> and HEADERS <header>...")
set(nothing_to_carry "weivel_carry_contracts(described): add a contract with weivel_contract first")
set(export_alone "weivel_carry_contracts(described): EXPORT <macro> and INCLUDE <header> go together")
set(another_directory "weivel_contract: described is defined in ${STANDARD}/test/describe/arguments, so call it there")
if(NOT DEFINED ${SCENARIO})
    message(FATAL_ERROR "unknown SCENARIO `${SCENARIO}`")
endif()
file(REMOVE_RECURSE ${WORK})
execute_process(COMMAND ${CMAKE_COMMAND} -S ${STANDARD}/test/describe/arguments -B ${WORK} -G ${GENERATOR}
        -DSTANDARD=${STANDARD} -DSCENARIO=${SCENARIO}
    RESULT_VARIABLE code OUTPUT_VARIABLE printed ERROR_VARIABLE errors)
if(code STREQUAL "0")
    message(FATAL_ERROR "the ${SCENARIO} call was configured: ${printed}")
endif()
string(REGEX REPLACE "[ \n]+" " " errors "${errors}")
string(FIND "${errors}" "${${SCENARIO}}" found)
if(found EQUAL -1)
    message(FATAL_ERROR "expected `${${SCENARIO}}`, got: ${errors}")
endif()
