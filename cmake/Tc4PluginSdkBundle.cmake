include_guard(GLOBAL)

# Capture script location at include time in a global property so callers in any
# directory scope (FetchContent parent/sibling or installed find_package) resolve it.
set_property(GLOBAL PROPERTY _TC4_PLUGINSDK_ASSEMBLE_BUNDLE_SCRIPT
  "${CMAKE_CURRENT_LIST_DIR}/Tc4PluginSdkAssembleBundle.cmake")

# Assemble a universal Linux .tc4lplugin directory bundle at build time:
#   <OUTPUT_DIR>/<BUNDLE_NAME>.tc4lplugin/
#     Contents/Resources/manifest.json   (regular file)
#     Contents/Linux/<EXECUTABLE_NAME>   (regular file, mode 0755, zero symlinks)
#
# Usage:
#   tc4_pluginsdk_add_tc4lplugin_bundle(
#     TARGET <executable-target>
#     BUNDLE_NAME <NameWithoutExtension>
#     MANIFEST <path/to/manifest.json>
#     [OUTPUT_DIR <dir>]
#     [EXECUTABLE_NAME <leaf-name>]
#   )
function(tc4_pluginsdk_add_tc4lplugin_bundle)
  cmake_parse_arguments(ARG "" "TARGET;BUNDLE_NAME;MANIFEST;OUTPUT_DIR;EXECUTABLE_NAME" "" ${ARGN})

  if(NOT ARG_TARGET)
    message(FATAL_ERROR "tc4_pluginsdk_add_tc4lplugin_bundle: TARGET is required")
  endif()
  if(NOT ARG_BUNDLE_NAME)
    message(FATAL_ERROR "tc4_pluginsdk_add_tc4lplugin_bundle: BUNDLE_NAME is required")
  endif()
  if(NOT ARG_MANIFEST)
    message(FATAL_ERROR "tc4_pluginsdk_add_tc4lplugin_bundle: MANIFEST is required")
  endif()

  if(ARG_OUTPUT_DIR)
    set(_output_dir "${ARG_OUTPUT_DIR}")
  else()
    set(_output_dir "$<TARGET_FILE_DIR:${ARG_TARGET}>")
  endif()

  if(ARG_EXECUTABLE_NAME)
    set(_executable_name "${ARG_EXECUTABLE_NAME}")
  else()
    set(_executable_name "$<TARGET_FILE_NAME:${ARG_TARGET}>")
  endif()

  get_property(_assemble_script GLOBAL PROPERTY _TC4_PLUGINSDK_ASSEMBLE_BUNDLE_SCRIPT)
  if(NOT _assemble_script OR NOT EXISTS "${_assemble_script}")
    message(FATAL_ERROR "tc4_pluginsdk_add_tc4lplugin_bundle: helper script not found: ${_assemble_script}")
  endif()

  set(_bundle_dir "${_output_dir}/${ARG_BUNDLE_NAME}.tc4lplugin")

  add_custom_command(TARGET ${ARG_TARGET} POST_BUILD
    COMMAND "${CMAKE_COMMAND}"
      "-DBUNDLE_DIR=${_bundle_dir}"
      "-DEXECUTABLE_SRC=$<TARGET_FILE:${ARG_TARGET}>"
      "-DEXECUTABLE_NAME=${_executable_name}"
      "-DMANIFEST_SRC=${ARG_MANIFEST}"
      -P "${_assemble_script}"
    COMMENT "Assembling ${ARG_BUNDLE_NAME}.tc4lplugin bundle"
    VERBATIM
  )
endfunction()
