include(own_standard.cmake)
include(text_descriptions.cmake)

function(standard_test name source)
    add_executable(${name} ${source}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    standard_strict_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60)
endfunction()

standard_test(abi_test abi_test weivel_standard)
standard_test(abi_shared_test abi_test weivel_standard_shared)
standard_test(json_test json_test weivel_standard)
standard_test(libffi_test libffi_test weivel_standard_libffi)
standard_test(json_shared_test json_test weivel_standard_shared)
standard_test(json_equality_test json_equality_test weivel_standard)
target_include_directories(json_equality_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
standard_test(manifest_test manifest_test weivel_standard weivel_core)
standard_test(manifest_shared_test manifest_test weivel_standard_shared weivel_core)
standard_test(manifest_memory_test manifest_memory_test weivel_standard_testing)
standard_test(json_memory_test json_memory_test weivel_standard_testing)
standard_test(validate_test validate_test weivel_standard)
target_sources(validate_test PRIVATE validate_rules.c)
standard_test(validate_shared_test validate_test weivel_standard_shared)
target_sources(validate_shared_test PRIVATE validate_rules.c)
standard_test(validate_memory_test validate_memory_test weivel_standard_testing)
standard_test(pattern_test pattern_test weivel_standard)
target_include_directories(pattern_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
standard_test(schema_parity_test schema_parity_test weivel_standard)
target_sources(schema_parity_test PRIVATE validate_rules.c)
target_include_directories(schema_parity_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(schema_parity_test PRIVATE
    WEIVEL_STANDARD_SCHEMA_PATH="${PROJECT_SOURCE_DIR}/schema/plugin.schema.json")
standard_test(identity_test identity_test weivel_standard)
target_include_directories(identity_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
standard_test(identity_memory_test identity_memory_test weivel_standard_testing)
standard_test(library_test library_test weivel_standard)
standard_test(library_shared_test library_test weivel_standard_shared)
standard_test(library_memory_test library_memory_test weivel_standard_testing)
standard_test(library_check_test library_check_test weivel_standard)
standard_test(library_check_shared_test library_check_test weivel_standard_shared)
standard_test(description_test description_test weivel_standard)
standard_test(description_shared_test description_test weivel_standard_shared)
standard_test(description_cancels_test description_cancels_test weivel_standard)
standard_test(description_memory_test description_memory_test weivel_standard_testing)
foreach(description_target description_test description_shared_test description_memory_test)
    target_sources(${description_target} PRIVATE description_fixture.c)
endforeach()

standard_test(describe_test describe_test weivel_describe_reader)
standard_test(describe_memory_test describe_memory_test weivel_describe_writer_testing)
standard_test(describe_program_memory_test describe_program_memory_test weivel_describe_writer_testing)
target_compile_definitions(describe_program_memory_test PRIVATE
    WEIVEL_DESCRIBE_PROGRAM_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}/describe-program-memory.c"
    WEIVEL_DESCRIBE_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/contracts/standard.contracts"
    WEIVEL_DESCRIBE_SCOPE_HEADER="${PROJECT_SOURCE_DIR}/include/weivel/scope.h")
foreach(describe_target describe_test describe_memory_test describe_program_memory_test)
    target_compile_definitions(${describe_target} PRIVATE
        WEIVEL_DESCRIBE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/describe"
        WEIVEL_DESCRIBE_SERVICES_HEADER="${PROJECT_SOURCE_DIR}/include/weivel/services.h")
endforeach()
standard_test(describe_services_test describe_services_test weivel_standard)
standard_test(describe_services_shared_test describe_services_test weivel_standard_shared)
foreach(services_target describe_services_test describe_services_shared_test)
    text_descriptions(${services_target} contracts/services.contracts
        weivel.scope services_test_scopes_description weivel.host services_test_host_description)
endforeach()

add_subdirectory(described)
standard_strict_warnings(weivel_standard_described)
add_subdirectory(echo)
standard_strict_warnings(weivel_standard_echo)
standard_test(echo_test echo_test weivel_standard weivel_standard_echo)
add_executable(echo_unload_test echo_unload_test.c)
target_link_libraries(echo_unload_test PRIVATE weivel_standard ${CMAKE_DL_LIBS})
target_include_directories(echo_unload_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(echo_unload_test weivel_standard_echo)
standard_strict_warnings(echo_unload_test)
add_test(NAME echo_unload_test COMMAND echo_unload_test $<TARGET_FILE:weivel_standard_echo>)
set_tests_properties(echo_unload_test PROPERTIES TIMEOUT 60)

add_subdirectory(reels)
standard_strict_warnings(weivel_standard_reels)
standard_test(reels_test reels_test weivel_standard weivel_standard_reels)
target_sources(reels_test PRIVATE test_threads.c)

foreach(described_test described_description_test described_calls_test)
    add_executable(${described_test} ${described_test}.c described/loader.c)
    target_link_libraries(${described_test} PRIVATE weivel_standard ${CMAKE_DL_LIBS})
    target_include_directories(${described_test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
    add_dependencies(${described_test} weivel_standard_described)
    standard_strict_warnings(${described_test})
    add_test(NAME ${described_test} COMMAND ${described_test} $<TARGET_FILE:weivel_standard_described>)
    set_tests_properties(${described_test} PROPERTIES TIMEOUT 60)
endforeach()
target_compile_definitions(described_description_test PRIVATE
    WEIVEL_DESCRIBED_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/described")

standard_test(record_test record_test weivel_record)
add_test(NAME record_program
    COMMAND ${CMAKE_COMMAND} -DRECORD=$<TARGET_FILE:weivel-record> -DLIBRARY=$<TARGET_FILE:weivel_standard_described>
        -DDECLARATION=${CMAKE_CURRENT_SOURCE_DIR}/described/library.json -DWORK=${CMAKE_CURRENT_BINARY_DIR}/record-program
        -P ${CMAKE_CURRENT_SOURCE_DIR}/record/program_check.cmake)
set_tests_properties(record_program PROPERTIES TIMEOUT 60)
weivel_test_contracts(weivel_standard_described DECLARATION described/library.json RECORD described/recorded.contracts)
add_subdirectory(misnamed)
standard_strict_warnings(weivel_standard_misnamed)
weivel_test_contracts(weivel_standard_shared
    DECLARATION ${PROJECT_SOURCE_DIR}/contracts/library.json RECORD ${PROJECT_SOURCE_DIR}/contracts/recorded.contracts)

function(layout_test name source)
    standard_test(${name} ${source} ${ARGN})
    target_sources(${name} PRIVATE fixtures.c)
    target_compile_definitions(${name} PRIVATE
        WEIVEL_STANDARD_FIXTURE_ROOT="${CMAKE_CURRENT_BINARY_DIR}/fixtures-${name}")
endfunction()
layout_test(layout_test layout_test weivel_standard)
layout_test(layout_shared_test layout_test weivel_standard_shared)
layout_test(layout_memory_test layout_memory_test weivel_standard_testing)

standard_test(event_bus_test event_bus_test weivel_standard)
standard_test(event_bus_shared_test event_bus_test weivel_standard_shared)
standard_test(event_bus_memory_test event_bus_memory_test weivel_standard_testing)
standard_test(event_bus_stress_test event_bus_stress_test weivel_standard)
foreach(threaded event_bus_test event_bus_shared_test event_bus_stress_test)
    target_sources(${threaded} PRIVATE test_threads.c)
endforeach()
set_tests_properties(event_bus_stress_test PROPERTIES TIMEOUT 300)
standard_test(services_test services_test weivel_standard)
standard_test(services_shared_test services_test weivel_standard_shared)
standard_test(sha256_test sha256_test weivel_standard)
standard_test(sha256_shared_test sha256_test weivel_standard_shared)
standard_test(mirrors_test mirrors_test weivel_standard)
standard_test(mirrors_shared_test mirrors_test weivel_standard_shared)
standard_test(mirrors_memory_test mirrors_memory_test weivel_standard_testing)
foreach(mirrors_target mirrors_test mirrors_shared_test)
    target_compile_definitions(${mirrors_target} PRIVATE
        WEIVEL_STANDARD_MIRRORS_FIXTURE="${CMAKE_CURRENT_BINARY_DIR}/${mirrors_target}-fixture.json")
endforeach()

add_executable(layouts layouts/layouts.c)
target_include_directories(layouts PRIVATE ${PROJECT_SOURCE_DIR}/include
    $<TARGET_PROPERTY:weivel_core,INTERFACE_INCLUDE_DIRECTORIES>)
standard_strict_warnings(layouts)
add_test(NAME layouts_list_every_public_struct_and_field
    COMMAND ${CMAKE_COMMAND} -DLAYOUTS=$<TARGET_FILE:layouts>
        -DHEADERS=${PROJECT_SOURCE_DIR}/include -P ${CMAKE_CURRENT_SOURCE_DIR}/layouts/layouts_check.cmake)
foreach(scenario
        layouts_check_reads_every_shape_of_field
        layouts_check_refuses_a_struct_without_a_layout
        layouts_check_refuses_a_layout_no_header_declares
        layouts_check_refuses_a_struct_defined_after_its_forward_typedef
        layouts_check_refuses_an_anonymous_typedef_struct
        layouts_check_refuses_a_struct_with_a_comment_before_its_brace
        layouts_check_refuses_a_forgotten_field
        layouts_check_refuses_fields_out_of_order
        layouts_check_refuses_fields_without_a_sizeof_line
        layouts_check_refuses_a_malformed_line)
    add_test(NAME ${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/layouts-work
            -DLAYOUTS=$<TARGET_FILE:layouts> -DHEADERS=${PROJECT_SOURCE_DIR}/include
            -DCHECK_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/layouts/layouts_check.cmake
            -P ${CMAKE_CURRENT_SOURCE_DIR}/layouts/layouts_check_test.cmake)
endforeach()

add_library(weivel_standard_wire_probe SHARED)
target_compile_definitions(weivel_standard_wire_probe PRIVATE WIRE_PROBE_BUILDING)
standard_strict_warnings(weivel_standard_wire_probe)
set_target_properties(weivel_standard_wire_probe PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
own_standard(weivel_standard_wire_probe)
text_descriptions(weivel_standard_wire_probe contracts/wire.contracts EXPORT WIRE_PROBE_API INCLUDE wire/probe.h
    TEXT wire_contracts
    wire.probe wire_probe_description
    wire.takes-definition wire_takes_definition_description
    wire.answers-definition wire_answers_definition_description
    wire.carries-definition wire_carries_definition_description
    wire.carries-description wire_carries_description_description
    wire.ninefold wire_ninefold_description
    wire.subscriptions wire_subscriptions_description
    wire.takes-offer wire_takes_offer_description
    wire.cancellable wire_cancellable_description
    wire.receipt-cancellable wire_receipt_cancellable_description
    wire.stoppable-subscriptions wire_stoppable_subscriptions_description)
add_test(NAME wire_probe_declares_what_its_text_holds
    COMMAND weivel-library check ${CMAKE_CURRENT_SOURCE_DIR}/wire/library.json $<TARGET_FILE:weivel_standard_wire_probe>)
set_tests_properties(wire_probe_declares_what_its_text_holds PROPERTIES TIMEOUT 60)

function(wire_test name source)
    standard_test(${name} ${source} ${ARGN} weivel_standard_wire_probe)
    target_sources(${name} PRIVATE wire/samples.c)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
endfunction()
wire_test(wire_codec_test wire_codec_test weivel_standard)
standard_test(wire_engine_test wire_engine_test weivel_standard weivel_standard_wire_probe)
target_sources(wire_engine_test PRIVATE test_threads.c wire/engine_pair.c)
target_include_directories(wire_engine_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(wire_engine_test PRIVATE weivel_standard_libffi)
standard_test(wire_served_handles_test wire_served_handles_test weivel_standard weivel_standard_wire_probe)
target_sources(wire_served_handles_test PRIVATE test_threads.c wire/engine_pair.c case_deadline.c)
target_include_directories(wire_served_handles_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(wire_served_handles_test PRIVATE weivel_standard_libffi)
text_descriptions(wire_served_handles_test contracts/spools.contracts INCLUDE wire/spools.h
    wire.spools spools_description)
standard_test(calls_test calls_test weivel_standard weivel_standard_wire_probe)
standard_test(calls_shared_test calls_test weivel_standard_shared weivel_standard_wire_probe)
standard_test(calls_memory_test calls_memory_test weivel_standard_testing weivel_standard_wire_probe)
standard_test(closures_test closures_test weivel_standard weivel_standard_wire_probe)
target_sources(closures_test PRIVATE test_threads.c)
standard_test(closures_shared_test closures_test weivel_standard_shared weivel_standard_wire_probe)
target_sources(closures_shared_test PRIVATE test_threads.c)
standard_test(closures_memory_test closures_memory_test weivel_standard_testing weivel_standard_wire_probe)
target_link_libraries(closures_memory_test PRIVATE weivel_standard_libffi)
if(WIN32)
    standard_test(closures_forbidden_test closures_forbidden_test weivel_standard weivel_standard_wire_probe)
endif()
standard_test(wire_staged_test wire_staged_test weivel_standard weivel_standard_wire_probe)
target_sources(wire_staged_test PRIVATE test_threads.c wire/engine_pair.c wire/samples.c)
target_include_directories(wire_staged_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(wire_staged_test PRIVATE weivel_standard_libffi)
standard_test(wire_release_test wire_release_test weivel_standard_testing weivel_standard_wire_probe)
target_sources(wire_release_test PRIVATE test_threads.c wire/engine_pair.c wire/samples.c)
target_link_libraries(wire_release_test PRIVATE weivel_standard_libffi)
text_descriptions(wire_release_test contracts/wire.contracts wire.releasing releasing_description)
standard_test(wire_driver_test wire_driver_test weivel_standard weivel_standard_wire_probe)
target_sources(wire_driver_test PRIVATE test_threads.c wire/endpoints.c)
target_include_directories(wire_driver_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_executable(wire_driver_memory_test wire_driver_test.c test_threads.c wire/endpoints.c)
target_link_libraries(wire_driver_memory_test PRIVATE weivel_standard_testing weivel_standard_wire_probe)
target_include_directories(wire_driver_memory_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
standard_strict_warnings(wire_driver_memory_test)
add_test(NAME wire_driver_memory_test COMMAND wire_driver_memory_test memory)
set_tests_properties(wire_driver_memory_test PROPERTIES TIMEOUT 60)
target_link_libraries(wire_driver_test PRIVATE weivel_standard_libffi)
target_link_libraries(wire_driver_memory_test PRIVATE weivel_standard_libffi)
standard_test(wire_pool_test wire_pool_test weivel_standard)
target_sources(wire_pool_test PRIVATE test_threads.c case_deadline.c)
target_include_directories(wire_pool_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
standard_test(wire_pump_test wire_pump_test weivel_standard weivel_standard_wire_probe)
target_sources(wire_pump_test PRIVATE test_threads.c wire/endpoints.c wire/filled_listener.c case_deadline.c)
target_include_directories(wire_pump_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(wire_pump_test PRIVATE weivel_standard_libffi)
set_tests_properties(wire_pump_test PROPERTIES TIMEOUT 300)
standard_test(wire_lane_test wire_lane_test weivel_standard)
target_include_directories(wire_lane_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(wire_lane_test PRIVATE WEIVEL_STANDARD_WIRE_LANE_TEST)
target_link_libraries(wire_lane_test PRIVATE weivel_standard_libffi)

if(WEIVEL_STANDARD_FUZZ)
    foreach(fuzz_target wire_engine_feed_fuzz wire_engine_feed_fuzz_fresh)
        add_executable(${fuzz_target} fuzz/wire_engine_feed_fuzz.c)
        target_link_libraries(${fuzz_target} PRIVATE weivel_standard weivel_standard_wire_probe)
        target_include_directories(${fuzz_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_options(${fuzz_target} PRIVATE -fsanitize=fuzzer)
        target_link_options(${fuzz_target} PRIVATE -fsanitize=fuzzer)
    endforeach()
    target_compile_definitions(wire_engine_feed_fuzz_fresh PRIVATE ENGINE_FUZZ_FRESH)
    add_executable(wire_engine_feed_fuzz_seeds fuzz/wire_engine_feed_fuzz.c)
    target_link_libraries(wire_engine_feed_fuzz_seeds PRIVATE weivel_standard weivel_standard_wire_probe)
    target_include_directories(wire_engine_feed_fuzz_seeds PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(wire_engine_feed_fuzz_seeds PRIVATE ENGINE_FUZZ_SEEDS)
    add_executable(wire_staged_fuzz fuzz/wire_staged_fuzz.c)
    target_link_libraries(wire_staged_fuzz PRIVATE weivel_standard weivel_standard_wire_probe weivel_standard_libffi)
    target_include_directories(wire_staged_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
    target_compile_options(wire_staged_fuzz PRIVATE -fsanitize=fuzzer)
    target_link_options(wire_staged_fuzz PRIVATE -fsanitize=fuzzer)
    add_executable(contracts_read_fuzz fuzz/contracts_read_fuzz.c)
    target_link_libraries(contracts_read_fuzz PRIVATE weivel_standard)
    target_compile_options(contracts_read_fuzz PRIVATE -fsanitize=fuzzer)
    target_link_options(contracts_read_fuzz PRIVATE -fsanitize=fuzzer)
endif()
wire_test(wire_kinds_test wire_kinds_test weivel_standard)
wire_test(wire_codec_shared_test wire_codec_test weivel_standard_shared)
wire_test(wire_memory_test wire_memory_test weivel_standard_testing)
standard_test(wire_engine_memory_test wire_engine_memory_test weivel_standard_testing weivel_standard_wire_probe)
standard_test(wire_outcome_test wire_outcome_test weivel_standard weivel_standard_wire_probe)
standard_test(wire_owed_test wire_owed_test weivel_standard weivel_standard_wire_probe)
standard_test(wire_pause_test wire_pause_test weivel_standard weivel_standard_wire_probe)
foreach(couple_test wire_engine_memory_test wire_outcome_test wire_owed_test wire_pause_test)
    target_sources(${couple_test} PRIVATE test_threads.c wire/engine_pair.c wire/engine_couple.c)
    target_include_directories(${couple_test} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${couple_test} PRIVATE weivel_standard_libffi)
endforeach()
foreach(transport_test wire_endpoint_test wire_handshake_test)
    standard_test(${transport_test} ${transport_test} weivel_standard)
    target_sources(${transport_test} PRIVATE test_threads.c wire/endpoints.c case_deadline.c)
    target_include_directories(${transport_test} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_tests_properties(${transport_test} PROPERTIES TIMEOUT 120)
endforeach()
target_sources(wire_endpoint_test PRIVATE wire/filled_listener.c)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(transport endpoint handshake)
        standard_test(wire_${transport}_darwin_test wire_${transport}_test weivel_standard)
        target_sources(wire_${transport}_darwin_test PRIVATE
            test_threads.c wire/endpoints.c case_deadline.c wire/darwin_sockets.c)
        target_include_directories(wire_${transport}_darwin_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
        target_link_options(wire_${transport}_darwin_test PRIVATE
            -Wl,--wrap=recv -Wl,--wrap=send -Wl,--wrap=connect -Wl,--wrap=getsockopt -Wl,--wrap=fcntl
            -Wl,--wrap=fcntl64)
        target_compile_definitions(wire_${transport}_darwin_test PRIVATE WIRE_TEST_DARWIN_SOCKETS)
        set_tests_properties(wire_${transport}_darwin_test PROPERTIES TIMEOUT 120)
    endforeach()
    target_sources(wire_endpoint_darwin_test PRIVATE wire/filled_listener.c)
    standard_test(wire_send_test wire_send_test weivel_standard)
    target_sources(wire_send_test PRIVATE test_threads.c wire/endpoints.c case_deadline.c)
    target_link_options(wire_send_test PRIVATE -Wl,--wrap=send -Wl,--wrap=shutdown -Wl,--wrap=fcntl -Wl,--wrap=fcntl64)
    standard_test(wire_lock_test wire_lock_test weivel_standard)
    target_sources(wire_lock_test PRIVATE test_threads.c wire/endpoints.c case_deadline.c)
    target_include_directories(wire_lock_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_options(wire_lock_test PRIVATE -Wl,--wrap=flock -Wl,--wrap=unlink)
endif()
standard_test(host_plan_test host_plan_test weivel_standard_testing)
target_include_directories(host_plan_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
standard_test(hmac_test hmac_test weivel_standard)
target_include_directories(hmac_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
wire_test(wire_stack_test wire_stack_test weivel_standard)
target_sources(wire_stack_test PRIVATE test_threads.c)

# A test reading the texts of test/contracts.
function(contracts_test name source)
    standard_test(${name} ${source} ${ARGN})
    target_sources(${name} PRIVATE contracts_support.c)
    target_compile_definitions(${name} PRIVATE WEIVEL_CONTRACTS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/contracts")
endfunction()
contracts_test(contracts_read_test contracts_read_test weivel_standard)
contracts_test(contracts_read_shared_test contracts_read_test weivel_standard_shared)
contracts_test(contracts_limits_test contracts_limits_test weivel_standard)
target_sources(contracts_limits_test PRIVATE test_threads.c)
contracts_test(contracts_memory_test contracts_memory_test weivel_standard_testing)
contracts_test(contracts_words_test contracts_words_test weivel_standard)
target_include_directories(contracts_words_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_tests_properties(contracts_words_test PROPERTIES TIMEOUT 120)

# The fingerprint two programs agree on over the wire, as it was when these texts were first read.
contracts_test(contracts_fingerprints_test contracts_fingerprints_test weivel_standard)

set(headers ${PROJECT_SOURCE_DIR}/include/weivel)
text_offsets(contracts/standard.contracts ${headers}/services.h ${headers}/events.h)
text_offsets(contracts/services.contracts ${headers}/services.h ${headers}/scope.h ${headers}/host.h)
text_offsets(contracts/forms.contracts ${headers}/services.h describe/every_form.h describe/nested_remote.h
    describe/nested.h describe/cancels.h)
text_offsets(contracts/described.contracts ${headers}/services.h described/described.h)
text_offsets(contracts/spools.contracts ${headers}/services.h wire/kinds.h wire/spools.h)
text_offsets(contracts/wire.contracts ${headers}/services.h wire/probe.h wire/kinds.h wire/releasing.h)

# What weivel-describe writes as text, held against the same texts.
contracts_test(describe_text_test describe_text_test weivel_describe_writer)
target_compile_definitions(describe_text_test PRIVATE WEIVEL_STANDARD_HEADERS="${PROJECT_SOURCE_DIR}/include/weivel"
    WEIVEL_DESCRIBE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/describe" WEIVEL_TEST_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}")

foreach(scenario written joined embedded unchanged refused usage)
    add_test(NAME describe_program_text_${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DDESCRIBE=$<TARGET_FILE:weivel-describe>
            -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/describe -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-text
            -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/text_check.cmake)
endforeach()

foreach(scenario no_origin two_origins no_header nothing_to_carry export_alone another_directory)
    add_test(NAME describe_function_refuses_${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DSTANDARD=${PROJECT_SOURCE_DIR}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-arguments-${scenario} -DGENERATOR=${CMAKE_GENERATOR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/arguments_check.cmake)
endforeach()
add_test(NAME describe_offsets_find_a_difference
    COMMAND ${CMAKE_COMMAND} -DCOMPARE=${PROJECT_SOURCE_DIR}/cmake/compare_offsets.cmake
        -DPROGRAM=$<TARGET_FILE:text_offsets_described> -DLIBRARY=$<TARGET_FILE:weivel-library>
        -DTEXT=${CMAKE_CURRENT_SOURCE_DIR}/contracts/described.contracts
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-offsets
        -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/offsets_check.cmake)

# weivel-library: a header made from each text read back, and a library carrying its text checked as its author does.
contracts_test(library_header_test library_header_test weivel_describe_writer weivel_library)
target_compile_definitions(library_header_test PRIVATE WEIVEL_STANDARD_HEADERS="${PROJECT_SOURCE_DIR}/include/weivel")

contracts_test(library_header_memory_test library_header_memory_test weivel_library_testing)

add_subdirectory(beside)

foreach(carried carried called)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${carried}_text.c
        COMMAND weivel-describe --embed ${CMAKE_CURRENT_BINARY_DIR}/${carried}_text.c
            ${CMAKE_CURRENT_SOURCE_DIR}/${carried}/${carried}.contracts ${carried}_text
        DEPENDS weivel-describe ${carried}/${carried}.contracts VERBATIM)
endforeach()
add_library(weivel_standard_carried SHARED carried/carried.c ${CMAKE_CURRENT_BINARY_DIR}/carried_text.c)
own_standard(weivel_standard_carried)
standard_strict_warnings(weivel_standard_carried)

weivel_test_contracts(weivel_standard_carried DECLARATION carried/library.json RECORD carried/recorded.contracts)
add_test(NAME library_check
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DLIBRARY=$<TARGET_FILE:weivel_standard_carried>
        -DCARRIED=${CMAKE_CURRENT_SOURCE_DIR}/carried -DWORK=${CMAKE_CURRENT_BINARY_DIR}/library-check
        -P ${CMAKE_CURRENT_SOURCE_DIR}/library/check_check.cmake)
add_test(NAME library_layout
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DLIBRARY=$<TARGET_FILE:weivel_standard_carried>
        -DTEXT=${CMAKE_CURRENT_SOURCE_DIR}/carried/carried.contracts
        -DDECLARATION=${CMAKE_CURRENT_SOURCE_DIR}/carried/library.json -DDOC=${PROJECT_SOURCE_DIR}/docs/structs.md
        -DPOINTER=${CMAKE_SIZEOF_VOID_P} -P ${CMAKE_CURRENT_SOURCE_DIR}/library/layout_check.cmake)

add_library(weivel_standard_called SHARED called/called.c ${CMAKE_CURRENT_BINARY_DIR}/called_text.c)
own_standard(weivel_standard_called)
standard_strict_warnings(weivel_standard_called)
add_test(NAME library_call
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DLIBRARY=$<TARGET_FILE:weivel_standard_called>
        -DCALLED=${CMAKE_CURRENT_SOURCE_DIR}/called -DWORK=${CMAKE_CURRENT_BINARY_DIR}/library-call
        -P ${CMAKE_CURRENT_SOURCE_DIR}/called/call_check.cmake)
add_executable(library_call_memory_test library_call_memory_test.c)
target_link_libraries(library_call_memory_test PRIVATE weivel_library_testing)
target_compile_definitions(library_call_memory_test PRIVATE CALLED_FILE="${CMAKE_CURRENT_SOURCE_DIR}/called/called.calls"
    CALLED_DECLARATION="${CMAKE_CURRENT_SOURCE_DIR}/called/library.json")
standard_strict_warnings(library_call_memory_test)
add_test(NAME library_call_memory_test COMMAND library_call_memory_test $<TARGET_FILE:weivel_standard_called>)

