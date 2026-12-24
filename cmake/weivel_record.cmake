include_guard(GLOBAL)

# weivel_record_contracts(<shared library target> DECLARATION <library.json> RECORD <file>)
#
# Adds the test `<target>_contracts`: it fails while the record, a text committed beside the library, does not say what
# the library's contracts hold, or when one of them no longer serves what was built with the record. What breaks and what
# to do instead is what the test prints. `weivel-record write` records what was added; tools/record/main.c says the rest.
function(weivel_record_contracts target)
    cmake_parse_arguments(RECORDED "" "DECLARATION;RECORD" "" ${ARGN})
    if(NOT RECORDED_DECLARATION OR NOT RECORDED_RECORD)
        message(FATAL_ERROR "weivel_record_contracts(${target}) needs DECLARATION <library.json> and RECORD <file>")
    endif()
    get_filename_component(declaration ${RECORDED_DECLARATION} ABSOLUTE)
    get_filename_component(record ${RECORDED_RECORD} ABSOLUTE)
    add_test(NAME ${target}_contracts
        COMMAND weivel-record check $<TARGET_FILE:${target}> ${declaration} ${record})
    set_tests_properties(${target}_contracts PROPERTIES TIMEOUT 60)
endfunction()
