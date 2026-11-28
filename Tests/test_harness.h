// Test harness — a minimal CHECK macro set. Real assertions,
// no fake passing tests: a failure prints the file/line and the
// process exits non-zero.
#pragma once

#include <cmath>
#include <cstdio>

inline int& phrazeTestFailures()
{
    static int failures = 0;
    return failures;
}

inline void phrazeCheck (bool condition, const char* expression,
                         const char* file, int line)
{
    if (! condition)
    {
        ++phrazeTestFailures();
        std::printf ("FAIL %s:%d: %s\n", file, line, expression);
    }
}

inline void phrazeCheckNear (double actual, double expected, double tolerance,
                             const char* expression, const char* file, int line)
{
    if (std::abs (actual - expected) > tolerance)
    {
        ++phrazeTestFailures();
        std::printf ("FAIL %s:%d: %s (got %f, expected %f +/- %f)\n",
                     file, line, expression, actual, expected, tolerance);
    }
}

#define CHECK(x) phrazeCheck ((x), #x, __FILE__, __LINE__)
#define CHECK_NEAR(a, b, eps) phrazeCheckNear ((a), (b), (eps), #a " ~= " #b, __FILE__, __LINE__)
