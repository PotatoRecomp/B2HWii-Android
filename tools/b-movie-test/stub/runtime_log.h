#pragma once
#include <cstdio>
#define RT_TAG_HLE "hle"
#define RT_LOGF(tag, ...) std::fprintf(stderr, "[" tag "] " __VA_ARGS__)
