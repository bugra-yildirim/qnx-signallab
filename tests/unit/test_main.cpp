// doctest uses isatty(); on QNX it is declared in <unistd.h> only when POSIX extensions
// are enabled (_QNX_SOURCE, set by CMake for QNX builds).
#if !defined(_WIN32)
#include <unistd.h>
#endif

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
