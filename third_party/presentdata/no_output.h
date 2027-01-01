#pragma once
// Included before each .cpp: PresentData's debug trace writes with wprintf, and here only the
// interface may print.
#include <cstdio>
#include <cstdint>
#include <cwchar>
#define wprintf(...) ((void)0)
