# The reels library. A project beside the standard's own that has added the standard, and so weivel_standard and
# weivel-describe, adds this folder too to build it.
include(${CMAKE_CURRENT_SOURCE_DIR}/../own_standard.cmake)
set(header ${CMAKE_CURRENT_SOURCE_DIR}/reels.h)
set(contracts ${CMAKE_CURRENT_BINARY_DIR}/reels.contracts)
set(text ${CMAKE_CURRENT_BINARY_DIR}/reels_text.c)
add_custom_command(OUTPUT ${text}
    COMMAND weivel-describe --text ${contracts} --contract reel-player --definition reel_player
        --answered-by reel_player_definition ${header}
    COMMAND weivel-describe --embed ${text} ${contracts} reels_contracts REELS_API ${header}
    DEPENDS weivel-describe ${header} VERBATIM)
add_library(weivel_standard_reels SHARED reels.c ${text})
target_compile_definitions(weivel_standard_reels PRIVATE REELS_BUILDING)
target_include_directories(weivel_standard_reels PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
own_standard(weivel_standard_reels)
set_target_properties(weivel_standard_reels PROPERTIES
    C_VISIBILITY_PRESET hidden
    ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/shared)
