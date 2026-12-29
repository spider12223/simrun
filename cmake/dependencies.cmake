include(FetchContent)

if(SIMRUN_SANITIZE)
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "The sanitizer build uses clang-cl on Windows.")
  endif()
  add_compile_options(-fsanitize=address)
  if(MSVC)
    # clang-cl 20 breaks every "catch (const X& e)" when it checks stack variables (a 10-line program
    # shows it), so on Windows only heap, globals and undefined behaviour are checked. The Linux
    # sanitizer build checks the stack too.
    add_compile_options("SHELL:-mllvm -asan-stack=0")
    # CMake calls the linker directly, so it needs to be told which of clang's runtime files to use.
    get_filename_component(CLANG_BIN ${CMAKE_CXX_COMPILER} DIRECTORY)
    file(GLOB CLANG_RT_DIR ${CLANG_BIN}/../lib/clang/*/lib/windows)
    link_libraries("${CLANG_RT_DIR}/clang_rt.asan_dynamic-x86_64.lib")
    add_link_options("/WHOLEARCHIVE:${CLANG_RT_DIR}/clang_rt.asan_static_runtime_thunk-x86_64.lib")
    file(GLOB ASAN_DLL "${CLANG_RT_DIR}/clang_rt.asan_dynamic-x86_64.dll")
    file(COPY ${ASAN_DLL} DESTINATION ${CMAKE_BINARY_DIR})
  else()
    add_compile_options(-fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

set(BOX2D_SAMPLES OFF)
set(BOX2D_UNIT_TESTS OFF)
set(BOX2D_VALIDATE OFF)
FetchContent_Declare(box2d SYSTEM
  URL https://github.com/erincatto/box2d/archive/refs/tags/v3.2.0.tar.gz
  URL_HASH SHA256=ffec747b27a2267016f8d0240d658c82d187fb2271fa0f69fcbe53fbc067180d)
FetchContent_Declare(tomlplusplus SYSTEM
  URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.5.2.tar.gz
  URL_HASH SHA256=d1fda591467cdf06f61ccf977cafca726c23a383445cbf3c41c1ba2457d6af17)
FetchContent_Declare(nlohmann_json SYSTEM
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
FetchContent_Declare(doctest SYSTEM
  URL https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz
  URL_HASH SHA256=174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331)
# SOURCE_SUBDIR points nowhere on purpose: we only want the files, and define the targets below.
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.4.9.tar.gz
  URL_HASH SHA256=2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
  SOURCE_SUBDIR none)
FetchContent_Declare(sol2_files
  URL https://github.com/ThePhD/sol2/archive/refs/tags/v3.5.0.tar.gz
  URL_HASH SHA256=86c0f6d2836b184a250fc2907091c076bf53c9603dd291eaebade36cc342e13c
  SOURCE_SUBDIR none)
FetchContent_MakeAvailable(box2d tomlplusplus nlohmann_json doctest lua sol2_files)

# Only the harmless parts of Lua are compiled: os, io, package, debug and coroutine are not in the
# program at all. lstate.c and lvm.c are wrapped: a fixed hash seed and faster counting (see the files).
file(GLOB LUA_SOURCES ${lua_SOURCE_DIR}/src/l*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac|lstate|lvm|linit|loadlib|liolib|loslib|ldblib|lcorolib)\\.c$")
add_library(lua STATIC ${LUA_SOURCES}
  ${CMAKE_SOURCE_DIR}/cmake/lua_fixed_seed.c ${CMAKE_SOURCE_DIR}/cmake/lua_fast_count.c)
target_include_directories(lua SYSTEM PUBLIC ${lua_SOURCE_DIR}/src)

add_library(sol2 INTERFACE)
target_include_directories(sol2 SYSTEM INTERFACE ${sol2_files_SOURCE_DIR}/include)
target_compile_definitions(sol2 INTERFACE SOL_ALL_SAFETIES_ON=1 SOL_PRINT_ERRORS=0)
target_link_libraries(sol2 INTERFACE lua)
