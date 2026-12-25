# How a library written in C carries the text of its contracts, from its headers. A library in another language needs
# none of this: it embeds a text written by hand or by weivel-describe.
#
# weivel_contract(<target> <id> DEFINITION <struct>
#                 ANSWERED_BY <function> | PROVIDED_BY_PLUGINS | MADE_AT_RUN_TIME
#                 HEADERS <header>... [TEXT_OF <text>...]
#                 [STATUS <type>] [REFUSAL <type>] [VALUE <type>] [TREE <type>])
#
# Adds one contract to the text <target> will carry, written by weivel-describe at build time from HEADERS, in the order
# given. ANSWERED_BY names the exported function answering its table. TEXT_OF names texts of other libraries whose
# contracts this one nests; their definitions are copied from there with their id and revision. STATUS, REFUSAL, VALUE
# and TREE name the types the headers use in those roles, the standard's own when left out. The value and tree types are
# known by name alone, so the header declaring them is not one of HEADERS.
#
# weivel_carry_contracts(<target> FUNCTION <function> [EXPORT <macro> INCLUDE <header>])
#
# Joins the contracts added so far, in their order, and gives <target> a source with the bytes and the exported function
# answering them, the one library.json names in `describedBy`. EXPORT is the macro it is declared with, defined by the
# header INCLUDE names. WEIVEL_CONTRACTS_TEXT of <target> is then the path of the text.
#
# Both are called from the directory that defines <target>: a generated source is known as generated only to its own
# directory under the policies of the standard's minimum CMake (CMP0118 OLD). weivel-describe runs on the build machine,
# so a cross-compiled library cannot be described.

include_guard(GLOBAL)

function(weivel_contracts_directory target result)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "weivel_contract: ${target} is not a target")
    endif()
    if(NOT TARGET weivel-describe OR NOT TARGET weivel_standard)
        message(FATAL_ERROR "weivel_contract: add the standard first, which builds weivel-describe")
    endif()
    get_target_property(defined_in ${target} SOURCE_DIR)
    if(NOT defined_in STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        message(FATAL_ERROR "weivel_contract: ${target} is defined in ${defined_in}, so call it there; a source "
            "generated in ${CMAKE_CURRENT_SOURCE_DIR} would not be known as generated to ${target}")
    endif()
    set(directory ${CMAKE_CURRENT_BINARY_DIR}/weivel_contracts/${target})
    file(MAKE_DIRECTORY ${directory})
    set(${result} ${directory} PARENT_SCOPE)
endfunction()

function(weivel_absolute_paths result)
    set(paths "")
    foreach(path IN LISTS ARGN)
        get_filename_component(absolute "${path}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND paths "${absolute}")
    endforeach()
    set(${result} "${paths}" PARENT_SCOPE)
endfunction()

function(weivel_contract target id)
    cmake_parse_arguments(CONTRACT "PROVIDED_BY_PLUGINS;MADE_AT_RUN_TIME"
        "DEFINITION;ANSWERED_BY;STATUS;REFUSAL;VALUE;TREE" "HEADERS;TEXT_OF" ${ARGN})
    if(CONTRACT_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "weivel_contract(${target} ${id}): `${CONTRACT_UNPARSED_ARGUMENTS}` belongs to no keyword")
    endif()
    if(NOT CONTRACT_DEFINITION OR NOT CONTRACT_HEADERS)
        message(FATAL_ERROR "weivel_contract(${target} ${id}) needs DEFINITION <struct> and HEADERS <header>...")
    endif()
    set(origins ${CONTRACT_ANSWERED_BY})
    foreach(origin PROVIDED_BY_PLUGINS MADE_AT_RUN_TIME)
        if(CONTRACT_${origin})
            list(APPEND origins ${origin})
        endif()
    endforeach()
    list(LENGTH origins count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "weivel_contract(${target} ${id}) needs exactly one of ANSWERED_BY <function>, "
            "PROVIDED_BY_PLUGINS and MADE_AT_RUN_TIME")
    endif()
    weivel_contracts_directory(${target} directory)
    weivel_absolute_paths(headers ${CONTRACT_HEADERS})
    weivel_absolute_paths(others ${CONTRACT_TEXT_OF})
    set(options --contract ${id} --definition ${CONTRACT_DEFINITION})
    if(CONTRACT_ANSWERED_BY)
        list(APPEND options --answered-by ${CONTRACT_ANSWERED_BY})
    endif()
    if(CONTRACT_PROVIDED_BY_PLUGINS)
        list(APPEND options --provided-by-plugins)
    endif()
    if(CONTRACT_MADE_AT_RUN_TIME)
        list(APPEND options --made-at-run-time)
    endif()
    foreach(role STATUS REFUSAL VALUE TREE)
        if(CONTRACT_${role})
            string(TOLOWER ${role} flag)
            list(APPEND options --${flag} ${CONTRACT_${role}})
        endif()
    endforeach()
    foreach(other IN LISTS others)
        list(APPEND options --text-of ${other})
    endforeach()
    set(text ${directory}/${id}.contracts)
    add_custom_command(OUTPUT ${text}
        COMMAND weivel-describe --text ${text} ${options} ${headers}
        DEPENDS weivel-describe ${headers} ${others}
        COMMENT "Describing ${id}"
        VERBATIM)
    set_property(TARGET ${target} APPEND PROPERTY WEIVEL_CONTRACT_TEXTS ${text})
    set_property(TARGET ${target} APPEND PROPERTY WEIVEL_CONTRACT_HEADERS ${headers})
endfunction()

function(weivel_carry_contracts target)
    cmake_parse_arguments(CARRIED "" "FUNCTION;EXPORT;INCLUDE" "" ${ARGN})
    if(CARRIED_UNPARSED_ARGUMENTS OR NOT CARRIED_FUNCTION)
        message(FATAL_ERROR "weivel_carry_contracts(${target}) needs FUNCTION <function> and takes EXPORT and INCLUDE")
    endif()
    if((CARRIED_EXPORT AND NOT CARRIED_INCLUDE) OR (CARRIED_INCLUDE AND NOT CARRIED_EXPORT))
        message(FATAL_ERROR "weivel_carry_contracts(${target}): EXPORT <macro> and INCLUDE <header> go together")
    endif()
    weivel_contracts_directory(${target} directory)
    get_target_property(texts ${target} WEIVEL_CONTRACT_TEXTS)
    if(NOT texts)
        message(FATAL_ERROR "weivel_carry_contracts(${target}): add a contract with weivel_contract first")
    endif()
    weivel_absolute_paths(include ${CARRIED_INCLUDE})
    set(whole ${directory}/whole.contracts)
    set(source ${directory}/${CARRIED_FUNCTION}.c)
    add_custom_command(OUTPUT ${whole}
        COMMAND weivel-describe --join ${whole} ${texts}
        DEPENDS weivel-describe ${texts}
        VERBATIM)
    add_custom_command(OUTPUT ${source}
        COMMAND weivel-describe --embed ${source} ${whole} ${CARRIED_FUNCTION} ${CARRIED_EXPORT} ${include}
        DEPENDS weivel-describe ${whole}
        COMMENT "Carrying the contracts of ${target}"
        VERBATIM)
    target_sources(${target} PRIVATE ${source})
    set_target_properties(${target} PROPERTIES WEIVEL_CONTRACTS_TEXT ${whole})
endfunction()
