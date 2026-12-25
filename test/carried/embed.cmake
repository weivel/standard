# -DTEXT=<text> -DOUTPUT=<C source> writes the text's bytes and a NUL as `carried_text`, line ends as LF.
file(READ ${TEXT} bytes HEX)
string(REGEX REPLACE "0d0a" "0a" bytes "${bytes}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
file(WRITE ${OUTPUT} "extern const char carried_text[];\nconst char carried_text[] = {${bytes}0};\n")
