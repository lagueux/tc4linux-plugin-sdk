include_guard(GLOBAL)

add_library(tc4_pluginsdk_warnings INTERFACE)
target_compile_options(tc4_pluginsdk_warnings INTERFACE
  -Wall
  -Wextra
  -Wpedantic
  -Wshadow
  -Wnon-virtual-dtor
  -Wold-style-cast
  -Wcast-align
  -Woverloaded-virtual
  -Wconversion
  -Wsign-conversion
  -Wnull-dereference
  -Wdouble-promotion
  -Wformat=2
  -Wimplicit-fallthrough
)

if(TC4_PLUGINSDK_WERROR)
  target_compile_options(tc4_pluginsdk_warnings INTERFACE -Werror)
endif()

# GCC 12 (Ubuntu 22.04 floor) reports a false-positive -Wrestrict on std::string at -O3.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
  target_compile_options(tc4_pluginsdk_warnings INTERFACE -Wno-restrict)
endif()
