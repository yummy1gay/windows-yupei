// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#define YU_GPI_SPB_MAGIC 0x50425359U
static inline unsigned YuGpiSpbCrc(const unsigned *words) {
    unsigned crc=~0U;
    const unsigned char *p=(const unsigned char *)words;
    for (unsigned i=0;i<380;i++) {
        crc^=p[i];
        for (unsigned b=0;b<8;b++) crc=(crc>>1)^((0U-(crc&1U))&0xedb88320U);
    }
    return ~crc;
}
static inline int YuGpiSpbValid(const unsigned *w,unsigned bytes) {
    return bytes==384 && w && w[0]==YU_GPI_SPB_MAGIC && w[1]==1 && w[2]==384 && w[95]==YuGpiSpbCrc(w);
}
