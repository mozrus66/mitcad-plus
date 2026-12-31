# SPDX-License-Identifier: MIT
# vcpkg's x64-windows triplet, release libraries only. The Windows release
# workflow builds RelWithDebInfo and does not link the debug libraries, and
# building both configurations roughly doubles Embree and OpenCASCADE.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
