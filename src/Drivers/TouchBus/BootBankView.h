// SPDX-License-Identifier: BSD-2-Clause
// Address-independent, read-only view of the build-pinned SRAM program.
// The caller owns/pins immutable bank storage for the entire view lifetime.
// This module performs no SPI, DMA, GPIO, allocation or firmware execution.
#pragma once
#include "BootBank.h"

typedef struct {
    const unsigned char *data;
    unsigned bytes,count,payload,payload_bytes,panel,crc;
} YuBootBankView;
typedef struct {
    const unsigned char *tx;
    unsigned kind,length,attempts,delay_ms,rx_offset,mask,expected;
} YuBootBankOperation;

static inline unsigned YuBootViewCrc(const unsigned char *data,unsigned bytes) {
    unsigned crc=~0U;
    for (unsigned i=0;i<bytes;i++) crc=YuDataCrc(crc,data[i]);
    return ~crc;
}
static inline int YuBootViewOperation(const YuBootBankView *v,unsigned index,YuBootBankOperation *out) {
    if (!v || !v->data || !out || index>=v->count) return 0;
    const unsigned *op=(const unsigned *)(v->data+96+32*index);
    unsigned kind=op[0],offset=op[1],length=op[2];
    if (kind<1 || kind>6 || offset>v->payload_bytes || length>v->payload_bytes-offset ||
        !op[3] || op[3]>200 || op[4]>10) return 0;
    if (kind==3) {
        if (length || !op[4] || op[5] || op[6] || op[7]) return 0;
    } else {
        if (length<2 || length>(kind==6?5450U:1024U) || op[5]>40) return 0;
        if (kind==5 && (length>44 || op[5]!=2 || op[6] || op[7])) return 0;
        if ((kind==2 || kind==4) && (op[5]>=length || (op[7]&~op[6]))) return 0;
        if (kind==6 && (length!=5450 || op[5] || op[6] || op[7])) return 0;
    }
    const unsigned char *tx=v->data+v->payload+offset;
    if (kind!=3 && ((kind==1)!=!!(tx[0]&0x80))) return 0;
    if (kind==6) for (unsigned i=0;i<length;i++) if (tx[i]) return 0;
    out->tx=tx;out->kind=kind;out->length=length;out->attempts=op[3];
    out->delay_ms=op[4];out->rx_offset=op[5];out->mask=op[6];out->expected=op[7];
    return 1;
}
static inline int YuBootViewInit(YuBootBankView *out,const unsigned char *data,unsigned bytes,
                                 unsigned expected_crc,const unsigned char firmware_sha256[32]) {
    if (!out) return 0;
    out->data=0;out->bytes=out->count=out->payload=out->payload_bytes=out->panel=out->crc=0;
    unsigned crc=0;
    if (!data || !firmware_sha256 || YuBootBankCheck(data,bytes,expected_crc,&crc)) return 0;
    const unsigned *w=(const unsigned *)data;
    // The expected CRC and firmware identity come from the trusted build,
    // never from a host IOCTL. Header identity is not signature verification.
    for (unsigned i=0;i<32;i++) if (data[64+i]!=firmware_sha256[i]) return 0;
    if (YuBootViewCrc(data+96,32*w[4])!=w[12] ||
        YuBootViewCrc(data+w[7],w[8])!=w[13]) return 0;
    YuBootBankView candidate={data,bytes,w[4],w[7],w[8],w[3],crc};
    for (unsigned i=0;i<candidate.count;i++) {
        YuBootBankOperation op;
        if (!YuBootViewOperation(&candidate,i,&op)) return 0;
    }
    *out=candidate;return 1;
}
static inline unsigned YuBootViewTxWord(const YuBootBankOperation *op,unsigned word) {
    if (!op || !op->tx || word>=(op->length+3)/4) return 0;
    unsigned start=word*4,value=0;
    for (unsigned i=0;i<4 && start+i<op->length;i++) value|=(unsigned)op->tx[start+i]<<(8*i);
    return value;
}
