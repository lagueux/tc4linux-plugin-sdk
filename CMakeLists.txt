cmake_minimum_required(VERSION 3.22)

project(tc4pluginsdk
  VERSION 1.0.0
  DESCRIPTION "Standalone C++23 plugin SDK for tc4linux (Wire SDK 2)"
  LANGUAGES CXX
)

option(TC4_PLUGINSDK_BUILD_TESTS "Build tc4pluginsdk test suites" ${PROJECT_IS_TOP_LEVEL})
option(TC4_PLUGINSDK_BUILD_SAMPLES "Build tc4pluginsdk sample plugins" ${PROJECT_IS_TOP_LEVEL})
option(TC4_PLUGINSDK_INSTALL "Generate install rules for tc4pluginsdk" ${PROJECT_IS_TOP_LEVEL})
option(TC4_PLUGINSDK_WERROR "Treat compiler warnings as errors" ${PROJECT_IS_TOP_LEVEL})

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

find_package(Qt6 REQUIRED COMPONENTS Core)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Tc4PluginSdkWarnings.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Tc4PluginSdkBundle.cmake")

add_library(tc4_pluginsdk
  src/wire.cpp
  src/payloads.cpp
  src/content.cpp
  src/content_payloads.cpp
  src/viewer_payloads.cpp
  src/manifest.cpp
  src/plugin_shell.cpp
  src/host_services.cpp
  src/file_system_plugin.cpp
  src/packer_plugin.cpp
  src/viewer_plugin.cpp
  src/plugin_server.cpp
  src/plugin_server_fs.cpp
)
add_library(tc4::pluginsdk ALIAS tc4_pluginsdk)

set_target_properties(tc4_pluginsdk PROPERTIES
  EXPORT_NAME pluginsdk
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON
)

target_compile_features(tc4_pluginsdk PUBLIC cxx_std_23)
target_include_directories(tc4_pluginsdk
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(tc4_pluginsdk
  PUBLIC Qt6::Core
  PRIVATE $<BUILD_INTERFACE:tc4_pluginsdk_warnings>
)

if(TC4_PLUGINSDK_BUILD_SAMPLES)
  add_subdirectory(samples/memoryfs)
endif()

if(TC4_PLUGINSDK_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(TC4_PLUGINSDK_INSTALL)
  install(TARGETS tc4_pluginsdk
    EXPORT tc4pluginsdkTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
  )

  install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/tc4"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
    FILES_MATCHING PATTERN "*.hpp"
  )

  install(EXPORT tc4pluginsdkTargets
    FILE tc4pluginsdkTargets.cmake
    NAMESPACE tc4::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tc4pluginsdk"
  )

  configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/tc4pluginsdkConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/tc4pluginsdkConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tc4pluginsdk"
  )

  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/tc4pluginsdkConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
  )

  install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/tc4pluginsdkConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/tc4pluginsdkConfigVersion.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Tc4PluginSdkBundle.cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Tc4PluginSdkAssembleBundle.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tc4pluginsdk"
  )
endif()
