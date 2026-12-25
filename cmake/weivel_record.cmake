include_guard(GLOBAL)

# weivel_check_contracts(<shared library target> DECLARATION <library.json>)
#
# Adds `<target>_checked` to the build: once the library is linked, `weivel-library check` compares it with its
# declaration, so a build stops at a misspelt function though nobody runs a test. The declaration and the text say the
# same, every function either names is exported, and each table is there, of its own and of the size its text comes to.
# A library built for another system cannot be loaded here, so there it adds nothing.
#
# weivel_test_contracts(<shared library target> DECLARATION <library.json> RECORD <file>)
#
# Has the build check the library, as weivel_check_contracts, and adds the tests of what it carries:
# - `<target>_check` runs that check once more over the library as it stands.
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

function(weivel_check_contracts target)
    cmake_parse_arguments(CHECKED "" "DECLARATION" "" ${ARGN})
    if(NOT CHECKED_DECLARATION)
        message(FATAL_ERROR "weivel_check_contracts(${target}) needs DECLARATION <library.json>")
    endif()
    if(CMAKE_CROSSCOMPILING)
        return()
    endif()
    get_filename_component(declaration ${CHECKED_DECLARATION} ABSOLUTE)
    set(stamp ${CMAKE_CURRENT_BINARY_DIR}/weivel_contracts/${target}.checked)
    add_custom_command(OUTPUT ${stamp}
        COMMAND weivel-library check ${declaration} $<TARGET_FILE:${target}>
        COMMAND ${CMAKE_COMMAND} -E touch ${stamp}
        DEPENDS weivel-library ${target} ${declaration}
        COMMENT "Checking ${target} against its declaration"
        VERBATIM)
    add_custom_target(${target}_checked ALL DEPENDS ${stamp})
endfunction()

function(weivel_test_contracts target)
    cmake_parse_arguments(RECORDED "" "DECLARATION;RECORD" "" ${ARGN})
    if(NOT RECORDED_DECLARATION OR NOT RECORDED_RECORD)
        message(FATAL_ERROR "weivel_test_contracts(${target}) needs DECLARATION <library.json> and RECORD <file>")
    endif()
    get_filename_component(declaration ${RECORDED_DECLARATION} ABSOLUTE)
    get_filename_component(record ${RECORDED_RECORD} ABSOLUTE)
    weivel_check_contracts(${target} DECLARATION ${declaration})
    add_custom_target(${target}_recorder ALL)
    add_dependencies(${target}_recorder weivel-library weivel-record)
    add_test(NAME ${target}_check COMMAND weivel-library check ${declaration} $<TARGET_FILE:${target}>)
    set_tests_properties(${target}_check PROPERTIES TIMEOUT 60)
    add_test(NAME ${target}_contracts
        COMMAND weivel-record check $<TARGET_FILE:${target}> ${declaration} ${record})
    set_tests_properties(${target}_contracts PROPERTIES TIMEOUT 60)
    weivel_test_offsets(${target})
endfunction()
