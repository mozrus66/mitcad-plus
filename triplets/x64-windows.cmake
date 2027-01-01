# SPDX-License-Identifier: MIT
# vcpkg's x64-windows triplet, release libraries only. The Windows release
# workflow builds RelWithDebInfo and does not link the debug libraries, and
# building both configurations roughly doubles Embree and OpenCASCADE.
# SDL 3 stays a shared library: MitCad loads SDL3.dll at run time
# (cmake/Gamepad.cmake) and does not link it.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)

if(PORT STREQUAL "sdl3")
  set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
