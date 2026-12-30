// SPDX-License-Identifier: BSD-2-Clause
// Caller-owned state for one serialized GPI SPI transport. No bank or OS API.
#pragma once
#include "OwnedDma.h"
#include "GpiRing.h"
#include "GpiChannel.h"
typedef struct {
    const YuNopIo *access;
    volatile YuDmaWord *memory;
    YuDmaWord root;
    YuControlResult *channels;
    YuRingResult *ring;
    unsigned (*capture_ready)(void *);
    void *capture_context;
} YuGpiWireIo;
typedef struct {
    unsigned status,cycles,remaining,wire_bytes;
} YuGpiWireResult;
