# Writes INPUT into OUTPUT as a byte array: wr::ui::kIndexHtml / kIndexHtmlSize.
file(READ ${INPUT} hex HEX)
string(LENGTH "${hex}" hexLength)
math(EXPR size "${hexLength} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x[0-9a-f][0-9a-f],){32}" "\\0\n" bytes "${bytes}")
file(WRITE ${OUTPUT} "// Generated from ui/index.html by cmake/embed.cmake. Do not edit.\n#include <cstddef>\nnamespace wr::ui {\nextern const unsigned char kIndexHtml[] = {\n${bytes}0x00};\nextern const size_t kIndexHtmlSize = ${size};\n}\n")
