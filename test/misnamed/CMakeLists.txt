# The tests weivel_test_contracts adds must tell an author of a table's function the library does not have, which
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
set_tests_properties(weivel_standard_misnamed_check PROPERTIES
    PASS_REGULAR_EXPRESSION "exports no `misnamed_tabel`")
