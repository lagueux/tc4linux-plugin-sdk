# External consumer: pulls the SDK with FetchContent and bundles a .tc4lplugin.
# Offline / local checkout: -DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK=/path/to/tc4linux-plugin-sdk
cmake_minimum_required(VERSION 3.22)
project(uat_fetchcontent_consumer LANGUAGES CXX)

set(TC4_PLUGINSDK_GIT_TAG "main" CACHE STRING "tc4linux-plugin-sdk git ref to fetch")

include(FetchContent)
FetchContent_Declare(tc4pluginsdk
  GIT_REPOSITORY https://github.com/lagueux/tc4linux-plugin-sdk.git
  GIT_TAG        ${TC4_PLUGINSDK_GIT_TAG}
  GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(tc4pluginsdk)

if(TC4_PLUGINSDK_BUILD_TESTS OR TC4_PLUGINSDK_BUILD_SAMPLES OR TC4_PLUGINSDK_INSTALL)
  message(FATAL_ERROR "SDK tests/samples/install must default OFF under FetchContent")
endif()

add_executable(uat_fetchcontent_plugin main.cpp)
set_target_properties(uat_fetchcontent_plugin PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
target_link_libraries(uat_fetchcontent_plugin PRIVATE tc4::pluginsdk)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET uat_fetchcontent_plugin
  BUNDLE_NAME UatFetchContent
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
