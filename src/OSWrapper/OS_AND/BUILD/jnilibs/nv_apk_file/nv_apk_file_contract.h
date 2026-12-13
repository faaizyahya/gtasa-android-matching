#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

// Shared by the Android NvAPK adapter and host-native contract tests.
inline bool NvAPKComputeSeekTarget(uint64_t size, uint64_t current, int64_t offset, int origin, uint64_t *target)
{
    if (!target || current > size)
        return false;
    uint64_t base;
    if (origin == SEEK_SET)
        base = 0;
    else if (origin == SEEK_CUR)
        base = current;
    else if (origin == SEEK_END)
        base = size;
    else
        return false;

    uint64_t resolved;
    if (offset < 0)
    {
        // Avoid negating INT64_MIN directly.
        uint64_t magnitude = (uint64_t)(-(offset + 1)) + 1;
        if (magnitude > base)
            return false;
        resolved = base - magnitude;
    }
    else
    {
        uint64_t positive = (uint64_t)offset;
        if (positive > UINT64_MAX - base)
            return false;
        resolved = base + positive;
    }
    if (resolved > size)
        return false;
    *target = resolved;
    return true;
}

inline size_t NvAPKCompleteElements(size_t elementSize, size_t requestedBytes, size_t actualBytes)
{
    if (elementSize == 0)
        return 0;
    if (actualBytes > requestedBytes)
        actualBytes = requestedBytes;
    return actualBytes / elementSize;
}
