// SPDX-License-Identifier: BSD-2-Clause
#pragma once
typedef unsigned long long YuDataWord;
static inline unsigned YuDataCrc(unsigned crc,unsigned byte) {
    crc^=byte;
    for (unsigned j=0;j<8;j++) crc=(crc>>1)^((0U-(crc&1U))&0xedb88320U);
    return crc;
}
