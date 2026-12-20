000069 linux-plugin-sdk-memoryfs-bundle (tc4linux-plugin-sdk#1, SDK 1.0.0)

SDK=/path/to/tc4linux-plugin-sdk checkout, FIX=this folder.

  fetchcontent-consumer/  external plugin pulling the SDK via FetchContent
  findpackage-consumer/   external plugin using an installed SDK via find_package
  verify-bundle-and-wire.py  stdlib checker: bundle layout + SDK 2 hello/fs.list + stderr isolation

SDK build + install (once):
  cmake -S "$SDK" -B /tmp/sdk-build -G Ninja && cmake --build /tmp/sdk-build
  cmake --install /tmp/sdk-build --prefix /tmp/sdk-prefix

FetchContent consumer (drop the -D for the default GitHub fetch of "main"):
  cmake -S "$FIX/fetchcontent-consumer" -B /tmp/fc -G Ninja -DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK="$SDK"
  cmake --build /tmp/fc

find_package consumer:
  cmake -S "$FIX/findpackage-consumer" -B /tmp/fp -G Ninja -DCMAKE_PREFIX_PATH=/tmp/sdk-prefix
  cmake --build /tmp/fp

Verify (each prints RESULT: PASS and exits 0):
  python3 "$FIX/verify-bundle-and-wire.py" /tmp/sdk-build/samples/memoryfs/MemoryFS.tc4lplugin --expect-entry readme.txt --expect-entry notes
  python3 "$FIX/verify-bundle-and-wire.py" /tmp/fc/UatFetchContent.tc4lplugin --expect-entry hello.txt --expect-stderr uat-stderr-only
  python3 "$FIX/verify-bundle-and-wire.py" /tmp/fp/UatFindPackage.tc4lplugin --expect-entry hello.txt --expect-stderr uat-stderr-only
