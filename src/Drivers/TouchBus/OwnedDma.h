// SPDX-License-Identifier: BSD-2-Clause
// Three page tables, one guard page and a private contiguous device aperture.
// The Windows caller must supply its own contiguous noncached allocation;
// valid geometry alone is not evidence that the caller owns physical memory.
#pragma once
#include "DmaTables.h"
#ifndef YU_OWNED_DMA_BYTES
#define YU_OWNED_DMA_BYTES 0x8000U
#endif
#define YU_OWNED_DMA_PAGES ((YU_OWNED_DMA_BYTES-0x4000U)/4096U)
#if (YU_OWNED_DMA_BYTES & 4095U) || YU_OWNED_DMA_BYTES < 0x8000U || YU_OWNED_DMA_PAGES > 512U
#error Invalid aperture geometry
#endif
#define YU_OWNED_DMA_GUARD 0xb4976e21U

static inline int YuOwnedDmaGeometry(YuDmaWord root,unsigned bytes) {
    return bytes==YU_OWNED_DMA_BYTES && root>=4096 && !(root&4095) &&
        root<=0x1000000000ULL-YU_OWNED_DMA_BYTES;
}
static inline YuDmaWord YuOwnedDmaTableWord(YuDmaWord root,unsigned index) {
    if (index==1) return (root+0x1000)|3;
    if (index==512) return (root+0x2000)|3;
    if (index>=1024 && index<1024+YU_OWNED_DMA_PAGES)
        return (root+0x4000+4096ULL*(index-1024))|YU_DMA_LEAF;
    return 0;
}
static inline int YuOwnedDmaBuild(volatile YuDmaWord *memory,YuDmaWord root,unsigned bytes) {
    if (!memory || ((YuDmaWord)memory&7) || !YuOwnedDmaGeometry(root,bytes)) return 0;
    for (unsigned i=0;i<YU_OWNED_DMA_BYTES/8;i++) memory[i]=0;
    for (unsigned i=0;i<1536;i++) memory[i]=YuOwnedDmaTableWord(root,i);
    volatile unsigned *gap=(volatile unsigned *)(memory+1536);
    for (unsigned i=0;i<1024;i++) gap[i]=YU_OWNED_DMA_GUARD;
    return 1;
}
static inline int YuOwnedDmaVerify(const volatile YuDmaWord *memory,YuDmaWord root,unsigned bytes) {
    if (!memory || ((YuDmaWord)memory&7) || !YuOwnedDmaGeometry(root,bytes)) return 0;
    for (unsigned i=0;i<1536;i++)
        if (memory[i]!=YuOwnedDmaTableWord(root,i)) return 0;
    const volatile unsigned *gap=(const volatile unsigned *)(memory+1536);
    for (unsigned i=0;i<1024;i++) if (gap[i]!=YU_OWNED_DMA_GUARD) return 0;
    return 1;
}
static inline int YuOwnedDmaLookup(const volatile YuDmaWord *memory,YuDmaWord root,
                                  unsigned bytes,YuDmaWord iova,YuDmaWord *physical) {
    if (!physical || !YuOwnedDmaVerify(memory,root,bytes) ||
        iova<YU_DMA_IOVA || iova>=YU_DMA_IOVA+4096ULL*YU_OWNED_DMA_PAGES) return 0;
    unsigned page=(unsigned)((iova-YU_DMA_IOVA)/4096);
    *physical=(memory[1024+page]&YU_DMA_PA_MASK)+(iova&4095);
    return 1;
}
