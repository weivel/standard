# -DTEXT=<text> -DOUTPUT=<C source> -DNAME=<name> writes the text's bytes and a NUL as `<name>`, line ends as LF.
file(READ ${TEXT} bytes HEX)
string(REGEX REPLACE "0d0a" "0a" bytes "${bytes}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
file(WRITE ${OUTPUT} "extern const char ${NAME}[];\nconst char ${NAME}[] = {${bytes}0};\n")
