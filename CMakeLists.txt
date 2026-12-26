cmake_minimum_required(VERSION 3.15)
project(weivel_standard C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)

# Without it a 32-bit Linux build fails stat and readdir with EOVERFLOW on a filesystem with 64-bit inode numbers.
if(UNIX AND NOT APPLE)
    add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

function(standard_strict_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()

set(WEIVEL_CORE_SOURCE_DIR ${PROJECT_SOURCE_DIR}/siblings/core CACHE PATH
    "The core checkout the standard builds against when no weivel_core target exists yet")

if(NOT TARGET weivel_core)
    if(NOT EXISTS ${WEIVEL_CORE_SOURCE_DIR}/CMakeLists.txt)
        message(FATAL_ERROR "no core at ${WEIVEL_CORE_SOURCE_DIR}: link or clone the core checkout to siblings/core "
            "(for example a directory junction or symlink pointing at the core repository), "
            "or pass -DWEIVEL_CORE_SOURCE_DIR=<core checkout>")
    endif()
    add_subdirectory(${WEIVEL_CORE_SOURCE_DIR} core EXCLUDE_FROM_ALL)
endif()

option(WEIVEL_STANDARD_FUZZ "Build the engine's libFuzzer harness, the standard's sources instrumented for it, with clang"
    OFF)
if(WEIVEL_STANDARD_FUZZ)
    add_compile_options(-fsanitize=fuzzer-no-link)
endif()

include(cmake/libffi.cmake)

set(WEIVEL_STANDARD_SOURCES
    src/allocation.c
    src/c_locale.c
    src/calls.c
    src/closures.c
    src/definition_reach.c
    src/described_paths.c
    src/contract_definitions.c
    src/contract_layout.c
    src/contract_lines.c
    src/contract_nesting.c
    src/contract_words.c
    src/contract_places.c
    src/contracts_read.c
    src/description.c
    src/description_faults.c
    src/event_bus.c
    src/file_names.c
    src/hmac.c
    src/identity.c
    src/json.c
    src/layout.c
    src/library.c
    src/library_check.c
    src/manifest.c
    src/mirrors.c
    src/named_index.c
    src/natural_layout.c
    src/patterns.c
    src/report.c
    src/services.c
    src/sha256.c
    src/sized.c
    src/utf8.c
    src/validate.c
    src/value_copy.c
    src/wire_canonical.c
    src/wire_contract.c
    src/wire_decode.c
    src/wire_described.c
    src/wire_encode.c
    src/wire_fingerprint.c
    src/wire_offered.c
    src/wire_reader.c
    src/wire_driver.c
    src/wire_endpoint.c
    src/wire_engine.c
    src/wire_engine_api.c
    src/wire_engine_calls.c
    src/wire_engine_cancel.c
    src/wire_engine_connection.c
    src/wire_engine_copy.c
    src/wire_engine_export.c
    src/wire_engine_import.c
    src/wire_engine_records.c
    src/wire_engine_references.c
    src/wire_engine_serve.c
    src/wire_engine_shape.c
    src/wire_engine_staged.c
    src/wire_staged_transcode.c
    src/wire_engine_stand_in.c
    src/wire_engine_tables.c
    src/wire_engine_write.c
    src/wire_frame.c
    src/wire_pool.c
    src/wire_pump.c
    src/wire_walk.c)
if(WIN32)
    list(APPEND WEIVEL_STANDARD_SOURCES src/files_windows.c src/lock_windows.c src/thread_windows.c
        src/wire_stream_windows.c)
else()
    list(APPEND WEIVEL_STANDARD_SOURCES src/files_posix.c src/lock_posix.c src/thread_posix.c src/wire_stream_posix.c)
endif()

function(standard_target target)
    target_include_directories(${target} PUBLIC include
        $<TARGET_PROPERTY:weivel_core,INTERFACE_INCLUDE_DIRECTORIES>)
    standard_strict_warnings(${target})
    target_link_libraries(${target} PRIVATE weivel_standard_libffi)
    if(WIN32)
        target_link_libraries(${target} PUBLIC advapi32 bcrypt)
    endif()
endfunction()

add_library(weivel_standard_objects OBJECT ${WEIVEL_STANDARD_SOURCES})
standard_target(weivel_standard_objects)
set_target_properties(weivel_standard_objects PROPERTIES POSITION_INDEPENDENT_CODE ON)

# weivel-describe links this one, since weivel_standard carries a text weivel-describe writes.
add_library(weivel_standard_undescribed STATIC EXCLUDE_FROM_ALL $<TARGET_OBJECTS:weivel_standard_objects>)
standard_target(weivel_standard_undescribed)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(weivel_standard_undescribed PUBLIC ${CMAKE_THREAD_LIBS_INIT})
endif()

add_library(weivel_standard STATIC $<TARGET_OBJECTS:weivel_standard_objects>)
standard_target(weivel_standard)
set_target_properties(weivel_standard PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(weivel_standard_testing STATIC EXCLUDE_FROM_ALL ${WEIVEL_STANDARD_SOURCES})
standard_target(weivel_standard_testing)
target_include_directories(weivel_standard_testing PUBLIC src)
target_compile_definitions(weivel_standard_testing PUBLIC WEIVEL_STANDARD_TESTING)

add_library(weivel_standard_shared SHARED ${WEIVEL_STANDARD_SOURCES})
standard_target(weivel_standard_shared)
target_compile_definitions(weivel_standard_shared
    PRIVATE WEIVEL_STANDARD_BUILDING_SHARED
    INTERFACE WEIVEL_STANDARD_USING_SHARED)
set_target_properties(weivel_standard_shared PROPERTIES
    OUTPUT_NAME weivel_standard
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)

add_subdirectory(tools/contracts)
add_subdirectory(tools/describe)
include(cmake/weivel_describe.cmake)
add_subdirectory(tools/record)
include(cmake/weivel_record.cmake)
add_subdirectory(tools/library)

function(standard_carries_its_contracts target)
    set(headers ${PROJECT_SOURCE_DIR}/include/weivel)
    foreach(service config secrets paths log)
        weivel_contract(${target} weivel.${service} DEFINITION weivel_standard_${service} MADE_AT_RUN_TIME
            HEADERS ${headers}/services.h)
    endforeach()
    weivel_contract(${target} weivel.events DEFINITION weivel_standard_events MADE_AT_RUN_TIME
        HEADERS ${headers}/services.h ${headers}/events.h)
    weivel_carry_contracts(${target} FUNCTION weivel_standard_own_contracts
        EXPORT WEIVEL_STANDARD_API INCLUDE ${headers}/standard_api.h)
    target_sources(${target} PRIVATE src/own_descriptions.c)
    if(NOT WIN32)
        target_link_libraries(${target} PUBLIC ${CMAKE_THREAD_LIBS_INIT})
    endif()
endfunction()

foreach(carrying weivel_standard weivel_standard_testing weivel_standard_shared)
    standard_carries_its_contracts(${carrying})
endforeach()

option(WEIVEL_STANDARD_TESTS "Build the tests when the standard is the top project, which takes a C++ compiler" ON)
if(WEIVEL_STANDARD_TESTS AND CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    enable_testing()
    add_subdirectory(test)
endif()
