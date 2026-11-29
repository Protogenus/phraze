// PhrazeTests — test runner. Real tests only (see Tests/README.md):
// scale lock, trim math, preset JSON round-trip, and a full audio
// render through the plugin. A failure prints and exits non-zero.
#include <JuceHeader.h>
#include <cstdio>
#include "test_harness.h"

void runScaleLockTests();
void runTrimMathTests();
void runWaveformTrimTests();
void runPresetJsonTests();
void runPluginRenderTests();
void runPitchShiftTests();
void runFormantPreservationTests();
void runGlideTests();
void runUtf8StringTests();
void runAutoSliceTests();
void runFactoryPresetTests();
void runKeyboardRootMarkerTests();
void runDetuneDiagTests();
void runFontDiagTests();
void runModulationDiagTests();
void runPitchDetectorTests();
void runAuditRound2Tests();
void runPackPresetSaveTests();
void runShiftQualityDiagTests();

int main()
{
    juce::initialiseJuce_GUI();

    runUtf8StringTests();
    runScaleLockTests();
    runTrimMathTests();
    runWaveformTrimTests();
    runPresetJsonTests();
    runPluginRenderTests();
    runPitchShiftTests();
    runFormantPreservationTests();
    runGlideTests();
    runAutoSliceTests();
    runFactoryPresetTests();
    runKeyboardRootMarkerTests();
    runDetuneDiagTests();
    runFontDiagTests();
    runModulationDiagTests();
    runPitchDetectorTests();
    runAuditRound2Tests();
    runPackPresetSaveTests();
    runShiftQualityDiagTests();

    const int failures = phrazeTestFailures();
    if (failures == 0)
        std::printf ("ALL TESTS PASSED\n");
    else
        std::printf ("%d TEST(S) FAILED\n", failures);

    juce::shutdownJuce_GUI();
    return failures == 0 ? 0 : 1;
}
