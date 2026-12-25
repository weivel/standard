# own_standard(<target>): a shared library of the tests keeps the copy of the standard linked into it to itself. ELF
# would otherwise let it call the copy of the program that loaded it, whose allocator a test may tell to fail.
function(own_standard target)
    target_link_libraries(${target} PRIVATE weivel_standard)
    if(UNIX AND NOT APPLE)
        target_link_options(${target} PRIVATE LINKER:--exclude-libs,ALL)
    endif()
endfunction()
