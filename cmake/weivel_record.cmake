include_guard(GLOBAL)

# weivel_test_contracts(<shared library target> DECLARATION <library.json> RECORD <file>)
#
# Adds the tests of what a library carries:
# - `<target>_check` runs `weivel-library check` over the built library: the declaration and the text say the same, every
#   function either names is exported, and each table is there, of its own and of the size its text comes to.
# - `<target>_contracts` fails while the record, a text committed beside the library, does not say what the library's
#   contracts hold, or when one of them no longer serves what was built with the record. What breaks and what to do
#   instead is what the test prints. `weivel-record write` records what was added; tools/record/main.c says the rest.
# - `<target>_offsets`, for a library whose text weivel_carry_contracts wrote, compares every offset its compiler chose,
#   and every number of an enum's entry, with those of the text.
set(WEIVEL_COMPARE_OFFSETS ${CMAKE_CURRENT_LIST_DIR}/compare_offsets.cmake CACHE INTERNAL "")

function(weivel_test_offsets target)
    get_target_property(text ${target} WEIVEL_CONTRACTS_TEXT)
    get_target_property(headers ${target} WEIVEL_CONTRACT_HEADERS)
    if(NOT text)
        return()
    endif()
    list(REMOVE_DUPLICATES headers)
    get_filename_component(directory ${text} DIRECTORY)
    set(source ${directory}/offsets.c)
    add_custom_command(OUTPUT ${source}
        COMMAND weivel-describe --offsets ${source} ${text} ${headers}
        DEPENDS weivel-describe ${text} ${headers}
        VERBATIM)
    add_executable(${target}_offsets ${source})
    target_include_directories(${target}_offsets PRIVATE $<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:weivel_standard,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(${target}_offsets PRIVATE $<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>)
    add_dependencies(${target}_offsets ${target})
    add_test(NAME ${target}_offsets
        COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:${target}_offsets> -DLIBRARY=$<TARGET_FILE:weivel-library>
            -DTEXT=${text} -P ${WEIVEL_COMPARE_OFFSETS})
    set_tests_properties(${target}_offsets PROPERTIES TIMEOUT 60)
endfunction()

function(weivel_test_contracts target)
    cmake_parse_arguments(RECORDED "" "DECLARATION;RECORD" "" ${ARGN})
    if(NOT RECORDED_DECLARATION OR NOT RECORDED_RECORD)
        message(FATAL_ERROR "weivel_test_contracts(${target}) needs DECLARATION <library.json> and RECORD <file>")
    endif()
    get_filename_component(declaration ${RECORDED_DECLARATION} ABSOLUTE)
    get_filename_component(record ${RECORDED_RECORD} ABSOLUTE)
    add_test(NAME ${target}_check COMMAND weivel-library check ${declaration} $<TARGET_FILE:${target}>)
    set_tests_properties(${target}_check PROPERTIES TIMEOUT 60)
    add_test(NAME ${target}_contracts
        COMMAND weivel-record check $<TARGET_FILE:${target}> ${declaration} ${record})
    set_tests_properties(${target}_contracts PROPERTIES TIMEOUT 60)
    weivel_test_offsets(${target})
endfunction()
