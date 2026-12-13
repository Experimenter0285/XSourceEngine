# Embeds a SPIR-V file as a C array. Usage:
#   cmake -DIN=shader.spv -DOUT=shader.inc -DSYM=xs_lit_vert -P embed_spv.cmake
# SPDX-License-Identifier: MIT OR Apache-2.0
file(READ "${IN}" HEX HEX)
string(LENGTH "${HEX}" HEXLEN)
math(EXPR NBYTES "${HEXLEN} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," ARR "${HEX}")
file(WRITE "${OUT}" "static const unsigned char ${SYM}[] = {${ARR}};\nstatic const unsigned long ${SYM}_size = ${NBYTES}ul;\n")
