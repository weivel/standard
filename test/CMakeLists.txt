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
standard_test(description_test description_test weivel_standard)
standard_test(description_shared_test description_test weivel_standard_shared)
standard_test(description_cancels_test description_cancels_test weivel_standard)
standard_test(description_memory_test description_memory_test weivel_standard_testing)
foreach(description_target description_test description_shared_test description_memory_test)
    target_sources(${description_target} PRIVATE description_fixture.c)
endforeach()

standard_test(describe_test describe_test weivel_describe_reader)
standard_test(describe_memory_test describe_memory_test weivel_describe_writer_testing)
standard_test(describe_write_test describe_write_test weivel_describe_writer)
standard_test(describe_program_memory_test describe_program_memory_test weivel_describe_writer_testing)
target_compile_definitions(describe_program_memory_test PRIVATE
    WEIVEL_DESCRIBE_PROGRAM_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}/describe-program-memory.c"
    WEIVEL_DESCRIBE_TEXT="${CMAKE_CURRENT_SOURCE_DIR}/contracts/standard.txt"
    WEIVEL_DESCRIBE_SCOPE_HEADER="${PROJECT_SOURCE_DIR}/include/weivel/scope.h")
foreach(describe_target describe_test describe_memory_test describe_write_test describe_program_memory_test)
    target_compile_definitions(${describe_target} PRIVATE
        WEIVEL_DESCRIBE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/describe"
        WEIVEL_DESCRIBE_SERVICES_HEADER="${PROJECT_SOURCE_DIR}/include/weivel/services.h")
endforeach()
target_sources(describe_write_test PRIVATE describe/golden/probe.c describe/golden/nested.c describe/golden/scanned.c
    describe/golden/cancels.c
    describe/remote.c)
target_include_directories(describe_write_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/describe)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/describe-actual)
target_compile_definitions(describe_write_test PRIVATE
    WEIVEL_DESCRIBE_ACTUAL="${CMAKE_CURRENT_BINARY_DIR}/describe-actual")

standard_test(describe_elsewhere_test describe_elsewhere_test weivel_standard)
target_sources(describe_elsewhere_test PRIVATE describe/remote.c)
target_include_directories(describe_elsewhere_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/describe)
weivel_describe(describe_elsewhere_test
    HEADERS describe/nested_remote.h describe/nested.h
    PREFIX elsewhere_
    SERVICE probe_lender SYMBOL elsewhere_lender_description
    DESCRIBED_ELSEWHERE probe_remote)

standard_test(describe_services_test describe_services_test weivel_standard)
standard_test(describe_services_shared_test describe_services_test weivel_standard_shared)
foreach(services_target describe_services_test describe_services_shared_test)
    set(headers ${PROJECT_SOURCE_DIR}/include/weivel)
    weivel_describe(${services_target}
        HEADERS ${headers}/services.h ${headers}/scope.h ${headers}/host.h ${headers}/descriptions.h
        PREFIX services_test_
        SERVICE weivel_standard_scopes SYMBOL services_test_scopes_description
            ANSWERED_BY services_test_scopes_definition
        SERVICE weivel_standard_host SYMBOL services_test_host_description
            ANSWERED_BY services_test_host_definition
        DESCRIBED_ELSEWHERE weivel_standard_config weivel_standard_secrets weivel_standard_paths weivel_standard_log)
    if(NOT WIN32)
        target_link_libraries(${services_target} PRIVATE ${CMAKE_THREAD_LIBS_INIT})
    endif()
endforeach()

add_library(weivel_standard_described SHARED described/described.c described/broken.c)
target_compile_definitions(weivel_standard_described PRIVATE DESCRIBED_BUILDING)
standard_strict_warnings(weivel_standard_described)
set_target_properties(weivel_standard_described PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
weivel_describe(weivel_standard_described
    HEADERS ${PROJECT_SOURCE_DIR}/include/weivel/services.h described/described.h
    PREFIX described_generated_
    EXPORT DESCRIBED_API
    SERVICE described_mirror SYMBOL described_mirror_description ANSWERED_BY described_mirror_definition
    SERVICE described_mirror SYMBOL described_mirror_without_halve_description
        ANSWERED_BY described_mirror_without_halve_definition
    SERVICE described_walker SYMBOL described_walker_description ANSWERED_BY described_walker_definition)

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
weivel_record_contracts(weivel_standard_described DECLARATION described/library.json RECORD described/contracts.txt)
weivel_record_contracts(weivel_standard_shared
    DECLARATION ${PROJECT_SOURCE_DIR}/contracts/library.json RECORD ${PROJECT_SOURCE_DIR}/contracts/recorded.txt)

foreach(scenario refused usage elsewhere answered unchanged)
    add_test(NAME describe_program_${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DDESCRIBE=$<TARGET_FILE:weivel-describe>
            -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/describe -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-program
            -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/program_check.cmake)
endforeach()

set(describe_compiler)
if(NOT CMAKE_GENERATOR MATCHES "Visual Studio|Xcode")
    set(describe_compiler -DCOMPILER=${CMAKE_C_COMPILER})
endif()
add_test(NAME describe_function_refuses_another_directory
    COMMAND ${CMAKE_COMMAND} -DSTANDARD=${PROJECT_SOURCE_DIR} -DCORE=${WEIVEL_CORE_SOURCE_DIR}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-elsewhere -DGENERATOR=${CMAKE_GENERATOR}
        -DPLATFORM=${CMAKE_GENERATOR_PLATFORM} -DTOOLSET=${CMAKE_GENERATOR_TOOLSET} ${describe_compiler}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/function_check.cmake)
set_tests_properties(describe_function_refuses_another_directory PROPERTIES TIMEOUT 300)
foreach(scenario answered_twice answered_for_two)
    add_test(NAME describe_function_refuses_${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DSTANDARD=${PROJECT_SOURCE_DIR}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-arguments-${scenario} -DGENERATOR=${CMAKE_GENERATOR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/arguments_check.cmake)
    set_tests_properties(describe_function_refuses_${scenario} PROPERTIES TIMEOUT 120)
endforeach()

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
weivel_describe(weivel_standard_wire_probe
    HEADERS ${PROJECT_SOURCE_DIR}/include/weivel/services.h wire/probe.h
    PREFIX wire_probe_described_
    EXPORT WIRE_PROBE_API
    SERVICE probe SYMBOL wire_probe_description)
weivel_describe(weivel_standard_wire_probe
    HEADERS ${PROJECT_SOURCE_DIR}/include/weivel/services.h wire/kinds.h
    PREFIX wire_kinds_described_
    EXPORT WIRE_PROBE_API
    SERVICE takes_definition SYMBOL wire_takes_definition_description
    SERVICE answers_definition SYMBOL wire_answers_definition_description
    SERVICE carries_definition SYMBOL wire_carries_definition_description
    SERVICE carries_description SYMBOL wire_carries_description_description
    SERVICE ninefold SYMBOL wire_ninefold_description
    SERVICE subscriptions SYMBOL wire_subscriptions_description
    SERVICE takes_offer SYMBOL wire_takes_offer_description
    SERVICE cancellable SYMBOL wire_cancellable_description
    SERVICE receipt_cancellable SYMBOL wire_receipt_cancellable_description
    SERVICE stoppable_subscriptions SYMBOL wire_stoppable_subscriptions_description)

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
weivel_describe(wire_release_test
    HEADERS ${PROJECT_SOURCE_DIR}/include/weivel/services.h wire/kinds.h wire/releasing.h
    PREFIX releasing_described_
    SERVICE releasing SYMBOL releasing_description)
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
target_sources(wire_pump_test PRIVATE test_threads.c wire/endpoints.c case_deadline.c)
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
foreach(transport_test wire_endpoint_test wire_handshake_test)
    standard_test(${transport_test} ${transport_test} weivel_standard)
    target_sources(${transport_test} PRIVATE test_threads.c wire/endpoints.c case_deadline.c)
    target_include_directories(${transport_test} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_tests_properties(${transport_test} PROPERTIES TIMEOUT 120)
endforeach()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    standard_test(wire_handshake_darwin_test wire_handshake_test weivel_standard)
    target_sources(wire_handshake_darwin_test PRIVATE
        test_threads.c wire/endpoints.c case_deadline.c wire/darwin_sockets.c)
    target_include_directories(wire_handshake_darwin_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_options(wire_handshake_darwin_test PRIVATE -Wl,--wrap=recv -Wl,--wrap=connect)
    set_tests_properties(wire_handshake_darwin_test PROPERTIES TIMEOUT 120)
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
contracts_test(contracts_count_test contracts_count_test weivel_standard_testing)
target_sources(contracts_count_test PRIVATE test_threads.c)
contracts_test(contracts_memory_test contracts_memory_test weivel_standard_testing)

# Every description the compiler lays out in this build, held against the text that says the same.
contracts_test(contracts_described_test contracts_described_test weivel_standard weivel_standard_wire_probe
    weivel_standard_described)
target_sources(contracts_described_test PRIVATE describe/remote.c)
target_include_directories(contracts_described_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/describe)
set(headers ${PROJECT_SOURCE_DIR}/include/weivel)
weivel_describe(contracts_described_test
    HEADERS ${headers}/services.h ${headers}/scope.h ${headers}/host.h ${headers}/descriptions.h
    PREFIX described_services_
    SERVICE weivel_standard_scopes SYMBOL contracts_scopes_description
    SERVICE weivel_standard_host SYMBOL contracts_host_description
    DESCRIBED_ELSEWHERE weivel_standard_config weivel_standard_secrets weivel_standard_paths weivel_standard_log)
weivel_describe(contracts_described_test
    HEADERS describe/nested_remote.h describe/nested.h
    PREFIX described_lender_
    SERVICE probe_lender SYMBOL contracts_lender_description
    DESCRIBED_ELSEWHERE probe_remote)
weivel_describe(contracts_described_test
    HEADERS ${headers}/services.h wire/kinds.h wire/releasing.h
    PREFIX described_releasing_
    SERVICE releasing SYMBOL contracts_releasing_description)
weivel_describe(contracts_described_test
    HEADERS ${headers}/services.h describe/every_form.h
    PREFIX described_every_form_
    SERVICE probe_definition SYMBOL contracts_every_form_description)
weivel_describe(contracts_described_test
    HEADERS describe/cancels.h
    PREFIX described_waiter_
    SERVICE probe_waiter SYMBOL contracts_waiter_description)
if(NOT WIN32)
    target_link_libraries(contracts_described_test PRIVATE ${CMAKE_THREAD_LIBS_INIT})
endif()

# What weivel-describe writes as text, held against the same texts.
contracts_test(describe_text_test describe_text_test weivel_describe_writer)
target_compile_definitions(describe_text_test PRIVATE WEIVEL_STANDARD_HEADERS="${PROJECT_SOURCE_DIR}/include/weivel"
    WEIVEL_DESCRIBE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/describe" WEIVEL_TEST_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}")

foreach(scenario written joined unchanged refused usage)
    add_test(NAME describe_program_text_${scenario}
        COMMAND ${CMAKE_COMMAND} -DSCENARIO=${scenario} -DDESCRIBE=$<TARGET_FILE:weivel-describe>
            -DFIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/describe -DWORK=${CMAKE_CURRENT_BINARY_DIR}/describe-text
            -P ${CMAKE_CURRENT_SOURCE_DIR}/describe/text_check.cmake)
endforeach()

# weivel-library: a header made from each text read back, and a library carrying its text checked as its author does.
contracts_test(library_header_test library_header_test weivel_describe_writer weivel_library)
target_compile_definitions(library_header_test PRIVATE WEIVEL_STANDARD_HEADERS="${PROJECT_SOURCE_DIR}/include/weivel")

contracts_test(library_header_memory_test library_header_memory_test weivel_library_testing)

add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/carried_text.c
    COMMAND ${CMAKE_COMMAND} -DTEXT=${CMAKE_CURRENT_SOURCE_DIR}/carried/carried.txt
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/carried_text.c -DNAME=carried_text -P ${CMAKE_CURRENT_SOURCE_DIR}/carried/embed.cmake
    DEPENDS carried/carried.txt carried/embed.cmake VERBATIM)
add_library(weivel_standard_carried SHARED carried/carried.c ${CMAKE_CURRENT_BINARY_DIR}/carried_text.c)
target_link_libraries(weivel_standard_carried PRIVATE weivel_standard)
standard_strict_warnings(weivel_standard_carried)

weivel_record_contracts(weivel_standard_carried DECLARATION carried/library.json RECORD carried/recorded.txt)
add_test(NAME library_check
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DLIBRARY=$<TARGET_FILE:weivel_standard_carried>
        -DCARRIED=${CMAKE_CURRENT_SOURCE_DIR}/carried -DWORK=${CMAKE_CURRENT_BINARY_DIR}/library-check
        -P ${CMAKE_CURRENT_SOURCE_DIR}/library/check_check.cmake)
add_test(NAME library_layout
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DLIBRARY=$<TARGET_FILE:weivel_standard_carried>
        -DTEXT=${CMAKE_CURRENT_SOURCE_DIR}/carried/carried.txt
        -DDECLARATION=${CMAKE_CURRENT_SOURCE_DIR}/carried/library.json -DDOC=${PROJECT_SOURCE_DIR}/docs/structs.md
        -DPOINTER=${CMAKE_SIZEOF_VOID_P} -P ${CMAKE_CURRENT_SOURCE_DIR}/library/layout_check.cmake)

add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/called_text.c
    COMMAND ${CMAKE_COMMAND} -DTEXT=${CMAKE_CURRENT_SOURCE_DIR}/called/called.contracts
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/called_text.c -DNAME=called_text
        -P ${CMAKE_CURRENT_SOURCE_DIR}/carried/embed.cmake
    DEPENDS called/called.contracts carried/embed.cmake VERBATIM)
add_library(weivel_standard_called SHARED called/called.c ${CMAKE_CURRENT_BINARY_DIR}/called_text.c)
target_link_libraries(weivel_standard_called PRIVATE weivel_standard)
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

contracts_test(contracts_bound_test contracts_bound_test weivel_standard_testing weivel_standard_described)
