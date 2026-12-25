# The described library. A project beside the standard's own that has added the standard, and so weivel_standard and
# weivel-describe, adds this folder too to build it.
set(text ${CMAKE_CURRENT_BINARY_DIR}/described_text.c)
set(contracts ${CMAKE_CURRENT_SOURCE_DIR}/../contracts/described.contracts)
add_custom_command(OUTPUT ${text}
    COMMAND weivel-describe --embed ${text} ${contracts} described_text
    DEPENDS weivel-describe ${contracts} VERBATIM)
add_library(weivel_standard_described SHARED described.c variants.c ${text})
target_compile_definitions(weivel_standard_described PRIVATE DESCRIBED_BUILDING)
target_include_directories(weivel_standard_described PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(weivel_standard_described PRIVATE weivel_standard)
set_target_properties(weivel_standard_described PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
