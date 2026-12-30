// SPDX-License-Identifier: BSD-2-Clause
// One APPS SE4 clock vote. No pinmux, RCG, IRQ or serial-engine writes.
#pragma once
#include "SpiResource.h"

typedef struct {
    unsigned (*load)(unsigned);
    void (*store)(unsigned,unsigned);
    void (*delay_ms)(unsigned);
} YuClockIo;
typedef struct {
    unsigned status,restore,sampled;
    unsigned votes[3],branch[3],command,source;
    unsigned engine[11];
} YuClockResult;

static void YuClockRelease(YuClockIo *io,YuClockResult *r) {
    const unsigned vote=YU_GCC_VOTE+YU_GCC_VOTE_OFF;
    const unsigned branch=YU_GCC_SE4+YU_GCC_CBCR;
    // Remove only the vote we added, preserving any other client's new bits.
    unsigned current=io->load(vote);
    r->restore=1;
    if (current==~0U) return;
    io->store(vote,current&~YU_SE4);
    r->votes[2]=io->load(vote);
    r->branch[2]=io->load(branch);
    r->restore=(r->votes[2]!=(current&~YU_SE4));
}
static void YuClockAcquire(YuClockIo *io,unsigned frequency,YuClockResult *r) {
    const unsigned vote=YU_GCC_VOTE+YU_GCC_VOTE_OFF;
    const unsigned branch=YU_GCC_SE4+YU_GCC_CBCR;
    const unsigned cmd=YU_GCC_SE4+YU_GCC_CMD;
    const unsigned ahb=YU_M_AHB|YU_S_AHB;
    static const unsigned offsets[11]={Y_PROTOCOL,Y_DISABLE,Y_SLAVE,Y_BUSY,
        Y_GSI,Y_DMA,Y_EVENTS,Y_TX_COUNT,Y_RX_COUNT,Y_TX_HW,Y_RX_HW};
    for (unsigned i=0;i<sizeof(*r)/sizeof(unsigned);i++) ((unsigned *)r)[i]=0;
    r->status=1; // Wrong timer or initial clock state; no write.
    if (frequency!=19200000U) return;
    r->votes[0]=io->load(vote);
    r->branch[0]=io->load(branch);
    r->command=io->load(cmd);
    r->source=io->load(cmd+4);
    if (r->votes[0]==~0U || (r->votes[0]&(ahb|YU_SE4))!=ahb ||
        !(r->branch[0]&0x80000000U) || r->branch[0]==~0U ||
        r->command==~0U || (r->command&1) || r->source==~0U ||
        (r->source&0x371f)>1) return;
    unsigned m=io->load(YU_GCC_AHB+YU_GCC_CBCR_M);
    unsigned s=io->load(YU_GCC_AHB+YU_GCC_CBCR_S);
    if ((m|s)&0x80000000U) return;
    // Preserve every unrelated vote, and never write any source configuration.
    io->store(vote,r->votes[0]|YU_SE4);
    r->votes[1]=io->load(vote);
    r->status=2; // The requested vote did not latch.
    if (r->votes[1]==~0U || !(r->votes[1]&YU_SE4)) goto restore;
    r->status=3; // Clock did not start within 20 ms.
    for (unsigned i=0;i<20;i++) {
        r->branch[1]=io->load(branch);
        if (!(r->branch[1]&0x80000000U)) break;
        io->delay_ms(1);
    }
    if (r->branch[1]&0x80000000U) goto restore;
    r->status=4; // Another clock configuration appeared; no GENI access.
    unsigned on_command=io->load(cmd);
    if (on_command==~0U || (on_command&~0x80000000U)!=(r->command&~0x80000000U)) goto restore;
    if (io->load(cmd+4)!=r->source) goto restore;
    r->status=5; // Inaccessible status register; no FIFO access or retries.
    for (unsigned i=0;i<11;i++) {
        r->engine[i]=io->load(YU_SPI_PAGE+offsets[i]);
        if (r->engine[i]==~0U) goto restore;
        r->sampled=i+1;
    }
    r->status=0;
    return;
restore:
    YuClockRelease(io,r);
}
