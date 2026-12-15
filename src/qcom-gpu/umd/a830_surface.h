#pragma once
#include <stdint.h>

struct A830Surface {
    uint64_t address, flagsAddress;
    uint32_t pitch, layerBytes, flagsPitch, flagsBytes;
    uint32_t tileMode, pitchAlignment, tileAll, mutableFormat;
};
