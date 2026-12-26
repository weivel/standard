function(library_commands target record)
    add_library(${target} STATIC ${ARGN} beside.c check.c checked.c declared.c header.c layout.c
        calls/arena.c calls/compare.c calls/covered.c calls/field.c calls/frame.c calls/given.c calls/heard.c
        calls/lines.c calls/prepared.c calls/run.c)
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/calls)
    target_link_libraries(${target} PUBLIC ${record})
    if(UNIX)
        target_link_libraries(${target} PUBLIC m)
    endif()
    standard_strict_warnings(${target})
endfunction()

library_commands(weivel_library weivel_record_described)
library_commands(weivel_library_testing weivel_record_testing EXCLUDE_FROM_ALL)

if(WIN32)
    set(library_platform ${PROJECT_SOURCE_DIR}/tools/describe/platform_windows.c)
else()
    set(library_platform ${PROJECT_SOURCE_DIR}/tools/describe/platform_posix.c
        ${PROJECT_SOURCE_DIR}/tools/describe/text.c)
endif()

if(WIN32)
    list(APPEND library_platform calls/apart_windows.c)
else()
    list(APPEND library_platform calls/apart_posix.c)
endif()
add_executable(weivel-library main.c calls/apart.c ${library_platform})
target_include_directories(weivel-library PRIVATE ${PROJECT_SOURCE_DIR}/tools/describe)
target_link_libraries(weivel-library PRIVATE weivel_library)
if(WIN32)
    target_link_libraries(weivel-library PRIVATE shell32)
endif()
standard_strict_warnings(weivel-library)
