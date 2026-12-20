include(FetchContent)

find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  set(_tc4_fc_extra)
  if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    list(APPEND _tc4_fc_extra DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  endif()
  FetchContent_Declare(Catch2
    URL      https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.0.tar.gz
    URL_HASH SHA256=0957cae5821b17ce07f0833aaa52b5137643a8382203221f363a8303c109af34
    ${_tc4_fc_extra}
  )
  FetchContent_MakeAvailable(Catch2)
endif()

add_executable(tc4_pluginsdk_tests
  wire_tests.cpp
  wire_number_tests.cpp
  manifest_tests.cpp
  packer_payload_tests.cpp
  content_payload_tests.cpp
  viewer_payload_tests.cpp
  plugin_server_transport_tests.cpp
  plugin_server_fs_tests.cpp
  plugin_server_dispatch_tests.cpp
  sample_memoryfs_tests.cpp
  plugin_server_adversarial_tests.cpp
  plugin_server_regression_tests.cpp
)

set_target_properties(tc4_pluginsdk_tests PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)

target_link_libraries(tc4_pluginsdk_tests
  PRIVATE
    tc4::pluginsdk
    Catch2::Catch2WithMain
    $<BUILD_INTERFACE:tc4_pluginsdk_warnings>
)

if(TARGET SamplePluginMemoryFS)
  add_dependencies(tc4_pluginsdk_tests SamplePluginMemoryFS)
  target_compile_definitions(tc4_pluginsdk_tests
    PRIVATE
      TC4_SAMPLE_MEMORYFS_BUNDLE_DIR="$<TARGET_FILE_DIR:SamplePluginMemoryFS>/MemoryFS.tc4lplugin"
  )
endif()

include(Catch)
catch_discover_tests(tc4_pluginsdk_tests)
