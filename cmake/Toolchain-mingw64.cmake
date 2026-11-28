# MinGW-w64 cross-compilation toolchain for the Windows VST3.
#
# The build machine is Linux, but the Windows version is the
# priority, so the Windows VST3 is cross-compiled from Linux with
# MinGW-w64. This is the standard way to produce a Windows plugin
# without a Windows machine. The same CMakeLists.txt and the same
# source build both targets; only the compiler changes.
#
# Usage (from ~/workspace/phraze):
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-mingw64.cmake \
#         -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-win -j2 --target PHRAZE_VST3
#
# The Windows VST3 is built, not the Standalone (the Standalone
# needs Windows audio/MIDI APIs that MinGW does not fully provide
# for JUCE's standalone client). The Linux Standalone is built
# natively for local testing instead.

set (CMAKE_SYSTEM_NAME Windows)
set (CMAKE_SYSTEM_PROCESSOR x86_64)

set (CMAKE_C_COMPILER   x86_64-w64-mingw32-gcc)
set (CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set (CMAKE_RC_COMPILER  x86_64-w64-mingw32-windres)

# Search for programs in the build host directories.
set (CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# Search for libraries and headers in the target directories.
set (CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set (CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set (CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# MinGW needs the Windows resource compiler for JUCE's binary data.
set (CMAKE_RC_COMPILER_INIT x86_64-w64-mingw32-windres)

# JUCE's headers rely on <cstring> being pulled in transitively by
# MSVC's headers; MinGW's libstdc++ does not do that, so several
# JUCE headers fail with 'strcmp' / 'strlen' / 'memset' / 'memcpy'
# not declared. Force-include it in every C++ translation unit.
# (Toolchain files run before project(), so this goes in the
# _INIT flag rather than add_compile_options.)
#
# The bundled MinGW-w64 11 headers stop at Direct2D 1.1, but JUCE 9
# includes <d2d1_3.h>. The missing Direct2D 1.2/1.3 headers
# (d2d1_2.h, d2d1_3.h, d2d1effects_1.h, d2d1effects_2.h, d2d1svg.h)
# are the real upstream mingw-w64 headers (public domain, from
# mingw-w64 master), kept in cmake/mingw-include/ and added here.
# They are header-only COM declarations; no extra library is needed.
#
# The same directory also holds the master uiautomationcore.h and
# uiautomation.h (which add ISelectionProvider2 / ITextProvider2,
# used by JUCE 9's accessibility code) and phraze_sdk_shim.h, which
# defines the UIA text-attribute IDs, the CaretPosition enum and the
# D2D1_SATURATION_PROP enum that even mingw-w64 master lacks. The
# shim is force-included so it is defined before JUCE's Windows
# code; it is fully #ifndef-guarded.
#
# Target Windows 10 RS1 (NTDDI_WIN10_RS1): the Direct2D 1.3
# interfaces JUCE uses (ID2D1DeviceContext3/4, ID2D1SpriteBatch)
# and the D2D effect properties (CLSID_D2D1Opacity,
# D2D1_OPACITY_PROP) are guarded by `#if NTDDI_VERSION >=
# NTDDI_WIN10_RS1`, and MinGW's default target is Windows 7, which
# hides them. Windows 10 RS1 (build 14393, Aug 2016) is the minimum
# any FL Studio user runs.
set (CMAKE_CXX_FLAGS_INIT "-include cstring -include phraze_sdk_shim.h -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000002 -I${CMAKE_CURRENT_LIST_DIR}/mingw-include")
