# A made header beside the project's own one that declares types of the same contracts, in one file as C and as C++. C++
# is enabled in this folder alone: its compiler may build for another pointer size than the C one, and says so in
# CMAKE_SIZEOF_VOID_P. A repository of the standard holds no C++, so each file of it is written here.
add_test(NAME library_header_program
    COMMAND ${CMAKE_COMMAND} -DTOOL=$<TARGET_FILE:weivel-library> -DDESCRIBE=$<TARGET_FILE:weivel-describe>
        -DBESIDE=${CMAKE_CURRENT_SOURCE_DIR} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/work
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../library/header_check.cmake)
include(CheckLanguage)
check_language(CXX)
set(cxx_compiler)
if(CMAKE_CXX_COMPILER)
    list(GET CMAKE_CXX_COMPILER 0 cxx_compiler)
    get_filename_component(cxx_compiler ${cxx_compiler} PROGRAM)
endif()
if(NOT cxx_compiler)
    message(FATAL_ERROR "no C++ compiler was found, which the tests need: install one, or pass "
        "-DWEIVEL_STANDARD_TESTS=OFF to build the library and the programs without the tests")
endif()
enable_language(CXX)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(made_beside ${CMAKE_CURRENT_BINARY_DIR})
file(WRITE ${made_beside}/beside.cpp "#include \"beside.c\"\n")
add_custom_command(OUTPUT ${made_beside}/orchard_contracts.h
    COMMAND weivel-library header --from orchard.h orchard_refusal --from orchard.h orchard_fruit
        --from orchard.h orchard_ladder --from orchard.h orchard_ripeness --from orchard.h orchard_ear
        --status orchard.h orchard_status
        ${CMAKE_CURRENT_SOURCE_DIR}/orchard.contracts > ${made_beside}/orchard_contracts.h
    DEPENDS weivel-library orchard.contracts VERBATIM)
add_custom_target(made_beside DEPENDS ${made_beside}/orchard_contracts.h)
add_executable(header_beside_c_test beside.c)
add_executable(header_beside_cpp_test ${made_beside}/beside.cpp)
foreach(language c cpp)
    add_dependencies(header_beside_${language}_test made_beside)
    target_include_directories(header_beside_${language}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${made_beside}
        ${CMAKE_CURRENT_SOURCE_DIR}/..)
    standard_strict_warnings(header_beside_${language}_test)
    add_test(NAME header_beside_${language}_test COMMAND header_beside_${language}_test)
    set_tests_properties(header_beside_${language}_test PROPERTIES TIMEOUT 60)
endforeach()

# header_refuses(<name> <said> <from> <to> [<from> <to>]...): the made header beside orchard.h with each <from> made
# <to> is not compiled, neither as C nor as C++, and the compiler says <said>.
function(header_refuses name said)
    set(directory ${made_beside}/${name})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/orchard.h)
    file(READ orchard.h header)
    math(EXPR last "${ARGC} - 1")
    foreach(at RANGE 2 ${last} 2)
        math(EXPR beside "${at} + 1")
        set(from "${ARGV${at}}")
        set(to "${ARGV${beside}}")
        string(FIND "${header}" "${from}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "orchard.h holds no `${from}`")
        endif()
        string(REPLACE "${from}" "${to}" header "${header}")
    endforeach()
    file(WRITE ${directory}/orchard.h "${header}")
    foreach(language c cpp)
        file(WRITE ${directory}/both.${language} "#include \"orchard_contracts.h\"\n")
        add_library(header_${name}_${language} OBJECT EXCLUDE_FROM_ALL ${directory}/both.${language})
        add_dependencies(header_${name}_${language} made_beside)
        target_include_directories(header_${name}_${language} PRIVATE ${directory} ${made_beside})
        add_test(NAME header_refuses_${name}_${language}
            COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --config $<CONFIG>
                --target header_${name}_${language})
        set_tests_properties(header_refuses_${name}_${language} PROPERTIES TIMEOUT 120
            PASS_REGULAR_EXPRESSION "${said}" RESOURCE_LOCK header_beside)
    endforeach()
endfunction()

set(member_said "has another place or size than its contract says")
header_refuses(member_moved "orchard_spot.tree ${member_said}" "uint32_t tree" "uint64_t tree")
header_refuses(member_grown_into_padding "orchard_fruit.ripeness ${member_said}" "uint32_t ripeness"
    "uint64_t ripeness")
header_refuses(member_added "orchard_spot has another size than its contract says" "uint32_t tree"
    "uint32_t tree, age")
header_refuses(members_swapped "orchard_refusal.detail ${member_said}" "*detail;" "*held;" "*fix;" "*detail;"
    "*held;" "*fix;")
header_refuses(structs_packed "structs are packed here" "typedef enum orchard_status {"
    "#pragma pack(push, 1)\ntypedef enum orchard_status {")
# A pack of 4 changes nothing where no type is aligned to more, as on Linux for i386.
if(WIN32 OR CMAKE_C_SIZEOF_DATA_PTR EQUAL 8)
    header_refuses(structs_packed_to_four "structs are packed here" "typedef enum orchard_status {"
        "#pragma pack(push, 4)\ntypedef enum orchard_status {")
endif()
header_refuses(entry_renumbered "ORCHARD_RIPE has another number than its contract says" "RIPE = 1" "RIPE = 2")
header_refuses(status_of_another_size "orchard_status has another size than its contract says"
    "typedef enum orchard_status {" "typedef uint64_t orchard_status; enum {" "} orchard_status" "}")

if(MSVC)
    add_library(header_before_c11 OBJECT EXCLUDE_FROM_ALL ${made_beside}/member_moved/both.c)
    set_target_properties(header_before_c11 PROPERTIES C_STANDARD 90)
    add_dependencies(header_before_c11 made_beside)
    target_include_directories(header_before_c11 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${made_beside})
    add_test(NAME header_refuses_c_before_c11
        COMMAND ${CMAKE_COMMAND} --build ${PROJECT_BINARY_DIR} --config $<CONFIG> --target header_before_c11)
    set_tests_properties(header_refuses_c_before_c11 PROPERTIES TIMEOUT 120
        PASS_REGULAR_EXPRESSION "which takes C11" RESOURCE_LOCK header_beside)
else()
    # A project that turns these warnings on compiles the made header as well, which the build itself holds.
    add_library(header_without_old_casts OBJECT ${made_beside}/member_moved/both.cpp)
    add_dependencies(header_without_old_casts made_beside)
    target_include_directories(header_without_old_casts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${made_beside})
    standard_strict_warnings(header_without_old_casts)
    target_compile_options(header_without_old_casts PRIVATE -Wold-style-cast -Wzero-as-null-pointer-constant)
endif()
