// TEMPORARY diagnostic: what typeface does each font helper actually
// return at runtime? Prints the typeface names so we can prove the
// logo uses Audiowide (or find out it does not).
#include "test_harness.h"
#include "PhrazeLookAndFeel.h"

void runFontDiagTests()
{
    const auto title = PhrazeLookAndFeel::titleFont (30);
    const auto display = PhrazeLookAndFeel::displayFont (20);
    const auto header = PhrazeLookAndFeel::headerFont (18);
    const auto body = PhrazeLookAndFeel::bodyFont (14);
    std::printf ("font diag: titleFont  -> \"%s\"\n",
                 title.getTypefacePtr() != nullptr
                     ? title.getTypefacePtr()->getName().toRawUTF8() : "(null)");
    std::printf ("font diag: displayFont -> \"%s\"\n",
                 display.getTypefacePtr() != nullptr
                     ? display.getTypefacePtr()->getName().toRawUTF8() : "(null)");
    std::printf ("font diag: headerFont -> \"%s\"\n",
                 header.getTypefacePtr() != nullptr
                     ? header.getTypefacePtr()->getName().toRawUTF8() : "(null)");
    std::printf ("font diag: bodyFont   -> \"%s\"\n",
                 body.getTypefacePtr() != nullptr
                     ? body.getTypefacePtr()->getName().toRawUTF8() : "(null)");
    CHECK (title.getTypefacePtr() != nullptr
           && title.getTypefacePtr()->getName() == "Audiowide");
}
