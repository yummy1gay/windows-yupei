// SPDX-License-Identifier: BSD-2-Clause
// Exclusive experimental SE4 transport resources; no IORT DMA owner is active.
#pragma once
#include "Board.h"
typedef struct { unsigned base,size,read_only; } YuGpiRegion;
static const YuGpiRegion YuGpiRegions[]={
    {0x00a10000U,0x14000U,0}, // All five APPS contexts inspected, only GPII0 written.
    {0x150d1000U,0x1000U,0}, // Local CB81 only. Firmware owns route setup.
    {YU_SPI_PAGE,YU_SPI_SIZE,0},
    {YU_SPI_PINS,4*YU_PAGE,0},
    {YU_GCC_SE4,YU_PAGE,1},
    {YU_GCC_AHB,YU_PAGE,1},
    {YU_GCC_VOTE,YU_PAGE,0},
};
#define YU_GPI_REGION_COUNT (sizeof(YuGpiRegions)/sizeof(YuGpiRegions[0]))
static inline unsigned YuGpiRegionIndex(unsigned long long base,unsigned size,unsigned read_only) {
    for (unsigned i=0;i<YU_GPI_REGION_COUNT;i++)
        if (base==YuGpiRegions[i].base && size==YuGpiRegions[i].size && read_only==YuGpiRegions[i].read_only) return i;
    return (unsigned)YU_GPI_REGION_COUNT;
}
