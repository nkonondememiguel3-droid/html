# cmake -DIN=<text file> -DOUT=<c file> -DNAME=<name> -P embed_text.cmake
# writes the file as the array `NAME`, ending with a 0, and NAME_size.
file(READ ${IN} hex HEX)
string(REGEX REPLACE "(................................)" "\\1\n" hex "${hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
file(WRITE ${OUT} "#include <stddef.h>
extern const char ${NAME}[];
extern const size_t ${NAME}_size;
const char ${NAME}[] = {
${hex}0};
const size_t ${NAME}_size = sizeof ${NAME} - 1;
")
