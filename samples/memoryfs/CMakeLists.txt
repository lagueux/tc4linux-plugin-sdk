add_executable(SamplePluginMemoryFS main.cpp)
set_target_properties(SamplePluginMemoryFS PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
)
target_link_libraries(SamplePluginMemoryFS
  PRIVATE
    tc4::pluginsdk
    $<BUILD_INTERFACE:tc4_pluginsdk_warnings>
)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET SamplePluginMemoryFS
  BUNDLE_NAME MemoryFS
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
