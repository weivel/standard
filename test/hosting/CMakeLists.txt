# A library that serves the host service and nothing else, built for the record of `weivel.host` alone: each library
# serving that contract carries it itself, so the standard's own record cannot hold it.
include(${CMAKE_CURRENT_SOURCE_DIR}/../own_standard.cmake)
set(standard_headers ${PROJECT_SOURCE_DIR}/include/weivel)
add_library(weivel_standard_hosting SHARED hosting.c)
target_compile_definitions(weivel_standard_hosting PRIVATE HOSTING_BUILDING)
own_standard(weivel_standard_hosting)
set_target_properties(weivel_standard_hosting PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
weivel_contract(weivel_standard_hosting weivel.host DEFINITION weivel_standard_host ANSWERED_BY hosting_definition
    HEADERS ${standard_headers}/services.h ${standard_headers}/host.h)
weivel_carry_contracts(weivel_standard_hosting FUNCTION hosting_contracts EXPORT HOSTING_API INCLUDE hosting.h)
weivel_test_contracts(weivel_standard_hosting DECLARATION library.json RECORD recorded.contracts)
