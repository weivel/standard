if(WIN32)
    set(CONTRACTS_LOADED_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/loaded_windows.c)
else()
    set(CONTRACTS_LOADED_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/loaded_posix.c)
endif()

# What weivel-describe, weivel-record and weivel-library share: the writer of a text of contracts, and loading a library.
function(contracts_library target standard)
    add_library(${target} STATIC ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/carried.c ${CMAKE_CURRENT_SOURCE_DIR}/compared.c ${CMAKE_CURRENT_SOURCE_DIR}/written.c
        ${CONTRACTS_LOADED_SOURCE})
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${target} PUBLIC ${standard} ${CMAKE_DL_LIBS})
    standard_strict_warnings(${target})
endfunction()

contracts_library(weivel_contracts weivel_standard_undescribed)
# weivel-library compares a library with what the standard describes, so it is built on the standard with its descriptions.
contracts_library(weivel_contracts_described weivel_standard)
contracts_library(weivel_contracts_testing weivel_standard_testing EXCLUDE_FROM_ALL)
