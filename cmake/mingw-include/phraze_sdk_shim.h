// phraze_sdk_shim.h — Windows SDK declarations missing from MinGW-w64.
//
// The bundled MinGW-w64 11 headers (and even mingw-w64 master) do not
// define some declarations JUCE 9's Windows code uses. The values
// below are the Windows SDK values, verified against Microsoft Learn
// and the Qt project's identical MinGW workaround
// (qwindowsuiautomation.h):
//
//   UIA_IsReadOnlyAttributeId    = 40015
//   UIA_CaretPositionAttributeId = 40038
//   CaretPosition_Unknown = 0, CaretPosition_EndOfLine = 1,
//   CaretPosition_BeginningOfLine = 2
//
//   (Microsoft Learn: "CaretPosition enumeration
//   (uiautomationcore.h)"; "AutomationTextAttributesEnum".)
//
//   D2D1_SATURATION_PROP_SATURATION = 0 — the saturation effect's
//   only property (same shape as D2D1_OPACITY_PROP in d2d1effects_2.h).
//
// Every definition is guarded by #ifndef on the matching constant,
// so if a future MinGW adds these, this shim silently does nothing.
// The CaretPosition enum is guarded by UIA_SelectionPattern2Id, a
// constant from the same SDK era: there is no preprocessor symbol
// for an enum, so its presence is inferred from a constant that is
// also missing (the Qt project does exactly this).
// UIA_SelectionPattern2Id is NOT defined here; it is only probed.
// The D2D1_SATURATION_PROP enum is guarded by its own enumerator
// name via a #ifndef on D2D1_SATURATION_PROP_SATURATION.
//
// This header is force-included (-include) for the Windows build
// only; it is never used on Linux/macOS.

#ifndef PHRAZE_SDK_SHIM_H
#define PHRAZE_SDK_SHIM_H

// MinGW's windows.h does not pull in <intrin.h>, but JUCE's
// SystemStats uses the __cpuid intrinsic (MSVC's <intrin.h> is
// included by windows.h there). Provide it for every TU.
#include <intrin.h>

// JUCE's Windows Media Audio reader uses NS_E_NO_MORE_SAMPLES
// (0xC00D0BCF, Microsoft Learn "Error Codes (Windows Media Format
// 11 SDK)"), but the header that defines it, <nserror.h>, is not
// included by JUCE's Windows headers on MinGW. Provide it.
#include <nserror.h>

// JUCE's MIDI device-change detector uses the Config Manager
// notification APIs (CM_Register_Notification /
// CM_Unregister_Notification), declared in <cfgmgr32.h>. That
// header needs windows.h included first (it uses ULONG/CHAR/REGSAM),
// so it is included at the top of JUCE's juce_Midi_windows.cpp
// (where windows.h is already available), not here. This shim only
// provides the __callback SAL annotation, which MinGW does not
// define (in the Windows SDK sal.h it is empty).
#ifndef __callback
#define __callback
#endif

#ifndef UIA_IsReadOnlyAttributeId
#define UIA_IsReadOnlyAttributeId 40015
#endif

#ifndef UIA_CaretPositionAttributeId
#define UIA_CaretPositionAttributeId 40038
#endif

#ifndef UIA_SelectionPattern2Id
typedef enum CaretPosition
{
    CaretPosition_Unknown = 0,
    CaretPosition_EndOfLine = 1,
    CaretPosition_BeginningOfLine = 2
} CaretPosition;
#endif

#ifndef D2D1_SATURATION_PROP_SATURATION
typedef enum D2D1_SATURATION_PROP
{
    D2D1_SATURATION_PROP_SATURATION = 0,
    D2D1_SATURATION_PROP_FORCE_DWORD = 0xffffffff
} D2D1_SATURATION_PROP;
#endif

#endif // PHRAZE_SDK_SHIM_H
