# text_descriptions(<target> <text> [EXPORT <macro> INCLUDE <header>] <id> <symbol> [<id> <symbol>]...)
#
# Gives <target> functions answering the descriptions of a text of test/contracts, `const weivel_standard_description
# *<symbol>(void)` each, so a test names a contract by a symbol. The text stands in the target, as in a library.
function(text_descriptions target text)
    cmake_parse_arguments(PARSE_ARGV 2 GIVEN "" "EXPORT;INCLUDE" "")
    get_filename_component(text ${text} ABSOLUTE)
    get_filename_component(name ${text} NAME_WE)
    set(directory ${CMAKE_CURRENT_BINARY_DIR}/text-descriptions/${target})
    file(MAKE_DIRECTORY ${directory})
    add_custom_command(OUTPUT ${directory}/${name}_text.c
        COMMAND weivel-describe --embed ${directory}/${name}_text.c ${text} ${target}_${name}_text
        DEPENDS weivel-describe ${text} VERBATIM)
    set(source "#include <stdlib.h>\n#include <string.h>\n\n#include \"weivel/contracts.h\"\n")
    if(GIVEN_INCLUDE)
        get_filename_component(include ${GIVEN_INCLUDE} ABSOLUTE)
        string(APPEND source "#include \"${include}\"\n")
    endif()
    string(APPEND source "\nextern const char *${target}_${name}_text(void);\n\n"
        "static const weivel_standard_description *described(const char *id) {\n"
        "    static weivel_standard_contracts *kept;\n"
        "    const char *text = ${target}_${name}_text();\n"
        "    if (kept == NULL && weivel_standard_read_contracts(text, strlen(text), &kept, NULL) != WEIVEL_STATUS_OK) {\n"
        "        abort();\n    }\n"
        "    return weivel_standard_contract_named(kept, id)->description;\n}\n")
    list(LENGTH GIVEN_UNPARSED_ARGUMENTS count)
    math(EXPR last "${count} - 1")
    foreach(at RANGE 0 ${last} 2)
        math(EXPR beside "${at} + 1")
        list(GET GIVEN_UNPARSED_ARGUMENTS ${at} id)
        list(GET GIVEN_UNPARSED_ARGUMENTS ${beside} symbol)
        string(APPEND source "\n${GIVEN_EXPORT} const weivel_standard_description *${symbol}(void);\n"
            "${GIVEN_EXPORT} const weivel_standard_description *${symbol}(void) {\n    return described(\"${id}\");\n}\n")
    endforeach()
    file(WRITE ${directory}/${name}.new "${source}")
    configure_file(${directory}/${name}.new ${directory}/${name}.c COPYONLY)
    target_sources(${target} PRIVATE ${directory}/${name}_text.c ${directory}/${name}.c)
endfunction()

# text_offsets(<text> <header>...): the test holding a text of test/contracts to what the compiler makes of its headers.
function(text_offsets text)
    get_filename_component(text ${text} ABSOLUTE)
    get_filename_component(name ${text} NAME_WE)
    string(REPLACE "-" "_" name ${name})
    set(headers)
    foreach(header IN LISTS ARGN)
        get_filename_component(header ${header} ABSOLUTE)
        list(APPEND headers ${header})
    endforeach()
    set(source ${CMAKE_CURRENT_BINARY_DIR}/text-descriptions/${name}_offsets.c)
    add_custom_command(OUTPUT ${source}
        COMMAND weivel-describe --offsets ${source} ${text} ${headers}
        DEPENDS weivel-describe ${text} ${headers} VERBATIM)
    add_executable(text_offsets_${name} ${source})
    target_link_libraries(text_offsets_${name} PRIVATE weivel_standard)
    target_include_directories(text_offsets_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/describe)
    add_test(NAME text_offsets_${name}
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:text_offsets_${name}>
            -DLIBRARY=$<TARGET_FILE:weivel-library> -DTEXT=${text} -P ${PROJECT_SOURCE_DIR}/cmake/compare_offsets.cmake)
endfunction()
