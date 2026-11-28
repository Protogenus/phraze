// UTF-8 string regression test.
//
// JUCE 9's String(const char*) treats the bytes as Latin-1, NOT UTF-8
// (see juce_String.cpp: the const char* constructor uses
// CharPointer_ASCII). Every non-ASCII user-visible string in PHRAZE
// must therefore go through juce::String::fromUTF8. A plain literal
// "-∞ dB" would decode as "-â dB" (the UTF-8 bytes read as Latin-1).
// This test locks that in, including the exact dB text the APVTS
// produces for the Mix Dry slider at its minimum.
#include <JuceHeader.h>
#include "test_harness.h"
#include "../Source/PluginProcessor.h"

void runUtf8StringTests()
{
    // fromUTF8 decodes the infinity sign as a single U+221E codepoint.
    const juce::String s = juce::String::fromUTF8 ("-∞ dB");
    CHECK (s.length() == 5);
    CHECK ((unsigned int) s[0] == 0x2D);   // '-'
    CHECK ((unsigned int) s[1] == 0x221E); // '∞'
    CHECK ((unsigned int) s[2] == 0x20);   // ' '
    CHECK ((unsigned int) s[3] == 0x64);   // 'd'
    CHECK ((unsigned int) s[4] == 0x42);   // 'B'

    // A plain const char* literal must NOT be used for non-ASCII text:
    // this documents the trap (it decodes as Latin-1 in JUCE 9).
    const juce::String broken ("-∞ dB");
    CHECK (broken.length() == 7);
    CHECK ((unsigned int) broken[1] == 0x00E2); // 'â' — the bug

    // The Dry level parameter's text at its minimum is exactly "-∞ dB".
    // (Set it to the minimum explicitly: the default is now 0.0 dB.)
    PhrazeAudioProcessor proc;
    auto* dry = proc.apvts.getParameter ("dryLevel");
    CHECK (dry != nullptr);
    if (dry != nullptr)
        dry->setValueNotifyingHost (0.0f); // minimum (-60 dB)
    CHECK (dry->getCurrentValueAsText() == juce::String::fromUTF8 ("-∞ dB"));
}
