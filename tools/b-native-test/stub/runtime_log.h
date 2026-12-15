#pragma once
#include <cstdio>
#define RT_TAG_RUNTIME "runtime"
#define RT_TAG_OS "os"
#define RT_TAG_VI "vi"
#define RT_LOGF(tag, ...) std::printf(__VA_ARGS__)
