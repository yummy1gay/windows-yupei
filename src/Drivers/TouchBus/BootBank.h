// SPDX-License-Identifier: BSD-2-Clause
// Read-only validation of a separate data bank. This does not execute its plan.
#pragma once
#include "Crc.h"
static unsigned YuBootBankCheck(const unsigned char *data,unsigned bytes,unsigned expected_crc,unsigned *crc) {
    *crc=0;
    if (((YuDataWord)data&3) || bytes<96 || bytes>256*1024 || (bytes&4095)) return 1;
    const unsigned *w=(const unsigned *)data;
    if (w[0]!=0x50545559 || w[1]!=0x00315442 || w[2]!=1 || w[3]>1 ||
        !w[4] || w[4]>4096 || w[5]!=32 || w[6]!=96 ||
        w[7]<96+32*w[4] || w[7]>bytes || w[8]>bytes-w[7] || w[9]!=bytes ||
        w[10]!=245760 || w[14]!=expected_crc || w[15]) return 1;
    unsigned value=~0U;
    for (unsigned i=0;i<bytes;i++) value=YuDataCrc(value,i>=56 && i<60?0:data[i]);
    *crc=~value;
    return *crc==expected_crc?0:2;
}
