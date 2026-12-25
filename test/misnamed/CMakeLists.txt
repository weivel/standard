# The build and the tests weivel_test_contracts adds must tell an author of a table's function the library does not have, which
# neither the compiler nor the linker sees.
include(${CMAKE_CURRENT_SOURCE_DIR}/../own_standard.cmake)
add_library(weivel_standard_misnamed SHARED misnamed.c)
own_standard(weivel_standard_misnamed)
target_include_directories(weivel_standard_misnamed PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(weivel_standard_misnamed PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
weivel_contract(weivel_standard_misnamed misnamed.table DEFINITION misnamed_definition ANSWERED_BY misnamed_tabel
    HEADERS misnamed.h)
weivel_carry_contracts(weivel_standard_misnamed FUNCTION misnamed_contracts
    EXPORT MISNAMED_API INCLUDE misnamed.h)
weivel_test_contracts(weivel_standard_misnamed DECLARATION library.json RECORD recorded.contracts)
if(TARGET weivel_standard_misnamed_checked)
    set_target_properties(weivel_standard_misnamed_checked PROPERTIES
        EXCLUDE_FROM_ALL TRUE EXCLUDE_FROM_DEFAULT_BUILD TRUE)
    add_test(NAME a_misspelt_function_stops_the_build
        COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --config $<CONFIG>
            --target weivel_standard_misnamed_checked)
    set_tests_properties(a_misspelt_function_stops_the_build PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
        PASS_REGULAR_EXPRESSION "exports no `misnamed_tabel`")
endif()
set_tests_properties(weivel_standard_misnamed_check PROPERTIES
    PASS_REGULAR_EXPRESSION "exports no `misnamed_tabel`")
