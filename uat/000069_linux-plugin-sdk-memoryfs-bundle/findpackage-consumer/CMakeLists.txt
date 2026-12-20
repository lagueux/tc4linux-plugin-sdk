# External consumer: uses an installed SDK via find_package and bundles a .tc4lplugin.
# Configure with -DCMAKE_PREFIX_PATH=/path/to/sdk-install-prefix
cmake_minimum_required(VERSION 3.22)
project(uat_findpackage_consumer LANGUAGES CXX)

find_package(tc4pluginsdk 1.0 CONFIG REQUIRED)

add_executable(uat_findpackage_plugin main.cpp)
set_target_properties(uat_findpackage_plugin PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
target_link_libraries(uat_findpackage_plugin PRIVATE tc4::pluginsdk)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET uat_findpackage_plugin
  BUNDLE_NAME UatFindPackage
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
