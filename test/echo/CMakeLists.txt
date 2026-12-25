# The echo library. A project beside the standard's own that has added the standard, and so weivel_standard and
# weivel-describe, adds this folder too to build it.
include(${CMAKE_CURRENT_SOURCE_DIR}/../own_standard.cmake)
set(texts)
function(echo_text function)
    set(described)
    while(ARGN)
        list(GET ARGN 0 id)
        list(GET ARGN 1 struct)
        list(GET ARGN 2 answering)
        list(REMOVE_AT ARGN 0 1 2)
        set(text ${CMAKE_CURRENT_BINARY_DIR}/${function}.${id}.contracts)
        add_custom_command(OUTPUT ${text}
            COMMAND weivel-describe --text ${text} --contract ${id} --definition ${struct} --answered-by ${answering}
                ${CMAKE_CURRENT_SOURCE_DIR}/echo.h
            DEPENDS weivel-describe echo.h VERBATIM)
        list(APPEND described ${text})
    endwhile()
    set(whole ${CMAKE_CURRENT_BINARY_DIR}/${function}.contracts)
    set(source ${CMAKE_CURRENT_BINARY_DIR}/${function}.c)
    add_custom_command(OUTPUT ${source}
        COMMAND weivel-describe --join ${whole} ${described}
        COMMAND weivel-describe --embed ${source} ${whole} ${function} ECHO_API ${CMAKE_CURRENT_SOURCE_DIR}/echo.h
        DEPENDS weivel-describe ${described} VERBATIM)
    set(texts ${texts} ${source} PARENT_SCOPE)
endfunction()

echo_text(echo_contracts echo echo_definition echo_service_definition)
echo_text(echo_both_contracts echo echo_definition echo_service_definition
    echo-other echo_definition echo_other_service_definition)
echo_text(echo_small_contracts echo echo_small echo_small_definition)
echo_text(echo_short_contracts echo echo_small echo_one_byte_short_definition)
echo_text(echo_long_contracts echo echo_small echo_one_byte_long_definition)
echo_text(echo_null_contracts echo echo_small echo_null_definition)

add_library(weivel_standard_echo SHARED echo.c ${texts})
target_compile_definitions(weivel_standard_echo PRIVATE ECHO_BUILDING)
target_include_directories(weivel_standard_echo PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
own_standard(weivel_standard_echo)
set_target_properties(weivel_standard_echo PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
