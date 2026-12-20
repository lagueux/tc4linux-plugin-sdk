if(NOT DEFINED BUNDLE_DIR OR NOT DEFINED EXECUTABLE_SRC OR NOT DEFINED EXECUTABLE_NAME OR NOT DEFINED MANIFEST_SRC)
  message(FATAL_ERROR "Tc4PluginSdkAssembleBundle.cmake requires BUNDLE_DIR, EXECUTABLE_SRC, EXECUTABLE_NAME, MANIFEST_SRC")
endif()

if(NOT EXISTS "${EXECUTABLE_SRC}")
  message(FATAL_ERROR "Plugin executable not found: ${EXECUTABLE_SRC}")
endif()
if(NOT EXISTS "${MANIFEST_SRC}")
  message(FATAL_ERROR "Plugin manifest not found: ${MANIFEST_SRC}")
endif()

file(REMOVE_RECURSE "${BUNDLE_DIR}")
file(MAKE_DIRECTORY "${BUNDLE_DIR}/Contents/Linux")
file(MAKE_DIRECTORY "${BUNDLE_DIR}/Contents/Resources")

# Regular files only (zero symlinks) matching tc4linux .tc4lplugin bundle rules.
file(COPY_FILE "${MANIFEST_SRC}" "${BUNDLE_DIR}/Contents/Resources/manifest.json")
file(COPY_FILE "${EXECUTABLE_SRC}" "${BUNDLE_DIR}/Contents/Linux/${EXECUTABLE_NAME}")

file(CHMOD "${BUNDLE_DIR}/Contents/Linux/${EXECUTABLE_NAME}"
  PERMISSIONS
    OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE
    WORLD_READ WORLD_EXECUTE
)
