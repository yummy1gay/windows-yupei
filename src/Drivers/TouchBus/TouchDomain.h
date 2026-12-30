// SPDX-License-Identifier: BSD-2-Clause
// Combined UFS + touch only. The reserved payload is unused by the installed
// OS boot. This single, zero L1 page maps nothing, even between driver loads.
#pragma once
#include "DmaTables.h"
#define YU_TOUCH_CB 0x150d1000U
#define YU_TOUCH_EMPTY YU_GPI_TABLE_PHYS
#define YU_TOUCH_TTBR(pa) ((81ULL<<48)|(pa))
typedef struct {
    unsigned (*load)(unsigned);
    int (*set)(unsigned,unsigned);
    YuDmaWord (*root)(void);
    int (*switch_root)(YuDmaWord);
    int (*sync)(void);
} YuTouchDomain;

static inline int YuTouchBank(const YuTouchDomain *io,YuDmaWord root) {
    return (io->load(YU_TOUCH_CB)&0x1f7U)==0x27 &&
           (io->load(YU_TOUCH_CB+0x10)&~0x60U)==YU_DMA_TCR2 &&
           io->load(YU_TOUCH_CB+0x30)==YU_DMA_TCR &&
           io->load(YU_TOUCH_CB+0x38)==YU_DMA_MAIR0 &&
           io->load(YU_TOUCH_CB+0x58)==0x400 &&
           !(io->load(YU_TOUCH_CB+0x7f4)&1) &&
           io->root()==YU_TOUCH_TTBR(root);
}
// Quiesced clients only. Keep M=1 throughout. Never release a buffer until
// the local invalidation and the parked TTBR have both been confirmed.
static inline int YuTouchSwitch(const YuTouchDomain *io,YuDmaWord from,YuDmaWord to) {
    if((from==YU_TOUCH_EMPTY)==(to==YU_TOUCH_EMPTY)) return 0;
    YuDmaWord os=from==YU_TOUCH_EMPTY?to:from;
    if(os<0x8c0000000ULL || os>0x9efff8000ULL || (os&4095)) return 0;
    return YuTouchBank(io,from) && io->switch_root(YU_TOUCH_TTBR(to)) &&
           io->sync() && YuTouchBank(io,to);
}

#if defined(YUPEI_TOUCH_FIRMWARE)
// Only firmware programs global registers. Verify all 133 entries, including
// masked matches and references through streams unrelated to our devices.
static inline int YuTouchRoutes(const YuTouchDomain *io,unsigned live) {
    if(io->load(0x15000000)!=0x2a0406 || io->load(0x15000020)!=0x4c017e85 ||
       io->load(0x15000024)!=0x60000053 || io->load(0x15000028)!=0x5111 ||
       io->load(0x15000048)) return 0;
    for(unsigned i=0;i<133;i++) {
        unsigned s=io->load(0x15000800+4*i),t=io->load(0x15000c00+4*i);
        if(!i) {
            if(s!=0x80000060 || t!=0x352) return 0;
        } else if(i==5 || i==6) {
            if(live) {
                if(s!=(i==5?0x800000b6U:0x800000a3U) || t!=0x351) return 0;
            } else if(s || (t && t!=0x20000)) return 0;
        } else if(s>>31) {
            unsigned bits=0x7fffU&~(s>>16);
            if(!((s^0x60)&bits) || !((s^0xb6)&bits) || !((s^0xa3)&bits) ||
               (!(t&0x30000) && ((t&255)==81 || (t&255)==82))) return 0;
        }
    }
    return 1;
}
static inline int YuTouchQuiet(const YuTouchDomain *io) {
    for(unsigned i=0;i<5;i++) {
        unsigned a=0xa10000+i*0x4000;
        if(io->load(a) || io->load(a+0x80) || io->load(a+0x1000)) return 0;
    }
    return 1;
}
static inline int YuTouchProvision(const YuTouchDomain *io) {
    if(!YuTouchRoutes(io,0) || !YuTouchQuiet(io)) return 0;
    unsigned old=io->load(YU_TOUCH_CB);
    // On this tablet disabled CB81 contains nonzero reset data in TTBR0,
    // TCR and MAIR. Never walk that table. With no valid route and M=0,
    // replace all stage-1 settings before enabling translation.
    if((old&1) || io->load(0x15001144) || io->load(0x15001944) ||
       (io->load(YU_TOUCH_CB+0x58)&~0x600U) ||
       (io->load(YU_TOUCH_CB+0x7f4)&1)) return 0;
    // Both routes stay invalid until a synchronized fault-only root is live.
    if(!io->set(0x15001944,1) || !io->set(0x15001144,0x1f300) ||
       !io->set(YU_TOUCH_CB+0x10,YU_DMA_TCR2) || !io->set(YU_TOUCH_CB+0x30,YU_DMA_TCR) ||
       !io->switch_root(YU_TOUCH_TTBR(YU_TOUCH_EMPTY)) ||
       !io->set(YU_TOUCH_CB+0x38,YU_DMA_MAIR0) || !io->sync() ||
       io->root()!=YU_TOUCH_TTBR(YU_TOUCH_EMPTY) || io->load(YU_TOUCH_CB)!=old ||
       !io->set(YU_TOUCH_CB,(old&~0x1d1U)|0x27) ||
       !YuTouchBank(io,YU_TOUCH_EMPTY) || !YuTouchQuiet(io) || !YuTouchRoutes(io,0)) return 0;
    // On partial failure retain the empty domain and abort this boot.
    return io->set(0x15000c14,0x351) && io->set(0x15000c18,0x351) &&
           io->set(0x15000814,0x800000b6U) && io->set(0x15000818,0x800000a3U) &&
           YuTouchRoutes(io,1) && YuTouchBank(io,YU_TOUCH_EMPTY);
}
#endif
