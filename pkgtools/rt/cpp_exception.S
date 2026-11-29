/* The Wasm exception tag C++ exceptions are thrown with (Wasm exception
 * handling). LLVM leaves it undefined in every object that throws or catches;
 * one definition per program is needed (Emscripten has the same file). */
.globl __cpp_exception
.tagtype __cpp_exception i32
__cpp_exception:
