cmake_minimum_required(VERSION 3.25)
project(simrun VERSION 1.2.0 LANGUAGES C CXX)

option(SIMRUN_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
# Static C runtime, so simrun.exe runs without installing anything else.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT IPO_WORKS LANGUAGES C CXX)
  set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ${IPO_WORKS})
endif()

if(NOT MSVC)
  # Without this, ARM processors round a * b + c differently, and the same scenario gives other last digits.
  add_compile_options(-ffp-contract=off)
endif()

include(cmake/dependencies.cmake)

find_package(Threads REQUIRED)

# --- examples are built into the program -----------------------------------
file(GLOB EXAMPLES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/examples/*.toml)
set(EXAMPLE_ENTRIES "")
foreach(example ${EXAMPLES})
  get_filename_component(name ${example} NAME_WE)
  file(READ ${example} text)
  string(APPEND EXAMPLE_ENTRIES "    {\"${name}\", R\"SIMRUN(${text})SIMRUN\"},\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${example})
endforeach()
file(CONFIGURE OUTPUT examples.cpp @ONLY CONTENT [[
#include "core/module.hpp"
const std::map<std::string, std::string>& simrun::examples() {
  static const std::map<std::string, std::string> all{
@EXAMPLE_ENTRIES@  };
  return all;
}
]])

# --- everything except main() ----------------------------------------------
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/cli.cpp src/core/*.cpp src/modules/*.cpp)
add_library(simrun_core STATIC ${CORE_SOURCES} ${CMAKE_BINARY_DIR}/examples.cpp)
target_include_directories(simrun_core PUBLIC src)
target_compile_definitions(simrun_core PUBLIC SIMRUN_VERSION="${PROJECT_VERSION}"
  $<$<BOOL:${SIMRUN_SANITIZE}>:SIMRUN_SANITIZE>)
target_link_libraries(simrun_core PUBLIC
  nlohmann_json::nlohmann_json tomlplusplus::tomlplusplus sol2 box2d::box2d Threads::Threads)

add_executable(simrun src/main.cpp)
# Same program plus a module that crashes, hangs or eats memory on purpose. Never installed.
add_executable(simrun_faulty src/main.cpp tests/faulty_module.cpp)
target_compile_definitions(simrun_faulty PRIVATE SIMRUN_FAULTY)
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS tests/test_*.cpp)
add_executable(simrun_tests ${TEST_SOURCES})
target_link_libraries(simrun_tests PRIVATE doctest::doctest)
target_compile_definitions(simrun_tests PRIVATE
  SIMRUN_EXE="$<TARGET_FILE:simrun>" SIMRUN_FAULTY_EXE="$<TARGET_FILE:simrun_faulty>")
add_dependencies(simrun_tests simrun simrun_faulty)

foreach(target simrun_core simrun simrun_faulty simrun_tests)
  if(MSVC)
    # 4702 (unreachable code) only fires inside sol2's templates, where /external:W0 cannot reach.
    target_compile_options(${target} PRIVATE /W4 /WX /wd4702 /utf-8 /bigobj)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endforeach()
if(SIMRUN_SANITIZE)
  foreach(target simrun_core simrun simrun_faulty simrun_tests)
    target_compile_options(${target} PRIVATE -fsanitize=undefined -fno-sanitize-recover=undefined)
  endforeach()
endif()
foreach(target simrun simrun_faulty simrun_tests)
  target_link_libraries(${target} PRIVATE simrun_core)
  if(WIN32)
    # Makes file names with any language's letters work.
    target_sources(${target} PRIVATE src/utf8.manifest)
  endif()
endforeach()

enable_testing()
foreach(suite core lua process combat timing path skilltree physics2d beat custom sweep examples)
  add_test(NAME ${suite} COMMAND simrun_tests --test-suite=${suite} --no-skipped-summary)
endforeach()
# Fails if a test sits in no suite, so nothing can be missed by the list above.
add_test(NAME no_unlisted_suite COMMAND simrun_tests
  --test-suite-exclude=core,lua,process,combat,timing,path,skilltree,physics2d,beat,custom,sweep,examples --count)
set_tests_properties(no_unlisted_suite PROPERTIES PASS_REGULAR_EXPRESSION "filters: 0")

install(TARGETS simrun RUNTIME DESTINATION .)
