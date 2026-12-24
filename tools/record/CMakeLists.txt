function(record_library target standard)
    add_library(${target} STATIC ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/render.c ${CMAKE_CURRENT_SOURCE_DIR}/compare.c)
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${target} PUBLIC ${standard})
    standard_strict_warnings(${target})
endfunction()

record_library(weivel_record weivel_standard_undescribed)

if(WIN32)
    set(record_platform symbols_windows.c ${PROJECT_SOURCE_DIR}/tools/describe/platform_windows.c)
else()
    set(record_platform symbols_posix.c ${PROJECT_SOURCE_DIR}/tools/describe/platform_posix.c
        ${PROJECT_SOURCE_DIR}/tools/describe/text.c)
endif()

add_executable(weivel-record main.c ${record_platform})
target_include_directories(weivel-record PRIVATE ${PROJECT_SOURCE_DIR}/tools/describe)
target_link_libraries(weivel-record PRIVATE weivel_record ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(weivel-record PRIVATE shell32)
endif()
standard_strict_warnings(weivel-record)
