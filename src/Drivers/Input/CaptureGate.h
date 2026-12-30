// SPDX-License-Identifier: BSD-2-Clause
// A normal fresh-IRQ admission immediately after GPI preparation, before GO.
#pragma once
#include "PdcCaptureLink.h"
#define YU_CAPTURE_GATE_MAGIC 0x47495359U // YSIG
#define YU_CAPTURE_GATE_LIMIT_US 1000U
#define YU_CAPTURE_GATE_REPORT_IOCTL 0x0022e0dcU // Kernel-only SpbCx query.
#define YU_SPB_CAPTURE_GATE_IOCTL 0x0022e0e0U
typedef struct {
    void *context;
    unsigned (*wait)(void *,YuPdcCaptureStamp *);
    unsigned (*ticks)(void *); // Precise interrupt time,100ns modulo2^32.
} YuCaptureGateIo;
static inline unsigned YuCaptureGateCrc(const unsigned *w) {
    unsigned crc=~0U;
    for (unsigned i=0;i<124;i++) {
        crc^=(w[i/4]>>(8*(i&3)))&255;
        for (unsigned k=0;k<8;k++) crc=(crc>>1)^((0U-(crc&1U))&0xedb88320U);
    }
    return ~crc;
}
static inline void YuCaptureGateInit(unsigned w[32],unsigned lo,unsigned hi) {
    for (unsigned i=0;i<32;i++) w[i]=0;
    w[0]=YU_CAPTURE_GATE_MAGIC;w[1]=1;w[2]=128;w[4]=lo;w[5]=hi;w[30]=YU_CAPTURE_GATE_LIMIT_US;
}
static inline void YuCaptureGateInitStream(unsigned w[32],unsigned lo,unsigned hi) {
    YuCaptureGateInit(w,lo,hi);w[1]=2; // Total admissions; keep the most recent eight in a ring.
}
static inline int YuCaptureGateValid(const unsigned *w,unsigned bytes) {
    return w && bytes==128 && w[0]==YU_CAPTURE_GATE_MAGIC && (w[1]==1 || w[1]==2) && w[2]==128 &&
        w[31]==YuCaptureGateCrc(w);
}
static inline int YuCaptureGateAdmit(const YuCaptureGateIo *io,unsigned w[32]) {
    unsigned total=w[7],index=total&7;w[6]++;
    if (w[1]==1 && total>=8) {w[3]|=1;return 0;}
    for (unsigned attempt=0;attempt<8;attempt++) {
        YuPdcCaptureStamp stamp={0};w[8]++;
        unsigned status=io->wait(io->context,&stamp);w[28]=status;
        if (status) {w[3]|=2;return 0;}
        unsigned now=io->ticks(io->context),elapsed=(unsigned)(now-stamp.irq_tick),us=elapsed/10;
        w[11]=us;if (us>w[10]) w[10]=us;w[29]=stamp.gpio_word;
        // PDC127 is edge triggered. A short pulse can already be low at ISR
        // entry, and the final idle frame has no following edge. A distinct
        // IRQ allows one read. Only a validated, newer THP packet reaches HID.
        if (stamp.count==stamp.baseline || (total && stamp.count==w[16+((total-1)&7)])) {
            w[3]|=4;return 0;
        }
        if (elapsed>YU_CAPTURE_GATE_LIMIT_US*10U) w[9]++;
        if (!total) {w[12]=stamp.irq_tick;w[13]=now;}
        w[14]=stamp.irq_tick;w[15]=now;w[16+index]=stamp.count;
        unsigned shift=16*(index&1);
        w[24+index/2]=(w[24+index/2]&~(65535U<<shift))|(us<<shift);w[7]++;return 1;
    }
    w[3]|=8;return 0;
}
