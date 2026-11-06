# Turns a SPIR-V file into a header holding it as an array of 32-bit words, so shaders are built
# into the executable. Run as: cmake -DINPUT=<spv> -DOUTPUT=<header> -DNAME=<symbol> -P this
file(READ "${INPUT}" contents HEX)
string(LENGTH "${contents}" length)
set(words "")
math(EXPR last "${length} - 8")
foreach(offset RANGE 0 ${last} 8)
    # SPIR-V is little-endian words, so each word's bytes come in reverse.
    string(SUBSTRING "${contents}" ${offset} 2 b0)
    math(EXPR o1 "${offset} + 2")
    math(EXPR o2 "${offset} + 4")
    math(EXPR o3 "${offset} + 6")
    string(SUBSTRING "${contents}" ${o1} 2 b1)
    string(SUBSTRING "${contents}" ${o2} 2 b2)
    string(SUBSTRING "${contents}" ${o3} 2 b3)
    string(APPEND words "0x${b3}${b2}${b1}${b0},")
endforeach()
file(WRITE "${OUTPUT}" "#pragma once\n// Built from a shader; don't edit.\n#include <cstdint>\ninline constexpr std::uint32_t ${NAME}[] = {${words}};\n")
