# Windows build (PHRAZE VST3)

The Windows VST3 is the priority deliverable. It is cross-compiled
from Linux with MinGW-w64 — there is no Windows machine here.

## How to build

```sh
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/Toolchain-mingw64.cmake \
      -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --target PHRAZE_All -j2
```

The result is `build-win/PHRAZE_artefacts/Release/VST3/PHRAZE.vst3`
(a Windows PE DLL bundle). Only the VST3 is built for Windows;
the Standalone is built natively on Linux for local testing.

## JUCE 9 does not support MinGW (local patches)

JUCE 9.0.5 explicitly rejects MinGW in
`third_party/JUCE/modules/juce_core/system/juce_TargetPlatform.h`
(`#error "MinGW is not supported. Please use an alternative
compiler."`). PHRAZE applies two local patches to the vendored
JUCE copy so the Windows VST3 can be cross-compiled:

1. **`juce_TargetPlatform.h`** — the `#error` guard is removed and
   64/32-bit detection is extended to MinGW (`JUCE_64BIT` when
   `_WIN64`). Without `JUCE_64BIT`, `pointer_sized_uint` is 32-bit
   and pointer casts in `juce_HashMap` lose precision. The patch is
   marked with a `PHRAZE local patch` comment in the file.
2. **`cmake/Toolchain-mingw64.cmake`** — `-include cstring` is
   force-included in every C++ translation unit. JUCE's headers rely
   on `<cstring>` being pulled in transitively by MSVC's headers;
   MinGW's libstdc++ does not do that, so `strcmp` / `strlen` /
   `memset` / `memcpy` are otherwise undeclared.

These patches are local to the vendored JUCE in `third_party/JUCE`
and must be re-applied if JUCE is re-cloned or upgraded. They are
NOT upstream JUCE behaviour.

## Verification

After building, verify the `.vst3` before shipping:

- `file` reports a PE32+ (x86-64) DLL.
- `x86_64-w64-mingw32-objdump -p` lists the `GetPluginFactory`
  export.
- The bundle contains `Contents/x86_64-win/PHRAZE.vst3` (the DLL)
  and `Contents/Resources/moduleinfo.json`.

The binary is NOT run on Windows from here. The user tests it in
FL Studio on Windows; that is the real load test.

## The supported alternative: MSVC

The compiler JUCE officially supports for Windows is MSVC. If the
MinGW build ever proves unstable in a host, the correct move is an
MSVC build — e.g. a GitHub Actions workflow on a Windows runner
(`windows-latest`, MSVC, CMake) that builds the same CMake project
and uploads the `.vst3` as an artifact. That needs a GitHub repo
for the PHRAZE source; it has not been set up.
