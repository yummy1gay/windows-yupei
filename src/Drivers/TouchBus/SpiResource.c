// SPDX-License-Identifier: MIT
#include "SpiResource.h"

static unsigned get16(const unsigned char *p) {
    return p[0]+((unsigned)p[1]<<8);
}
int YuSpiResource(const unsigned char *p,unsigned n) {
    // ACPI 6.4 GenericSerialBus SPI connection descriptor from Resource Hub.
    // Do not accept changes of clock, data size, direction, mode or target.
    if (!p || n<21 || p[0]!=0x8e || get16(p+1)<18 || get16(p+1)>n-3) return 0;
    if ((p[3]!=1 && p[3]!=2) || p[4]!=0 || p[5]!=2 || (p[6]&1) ||
        get16(p+7)!=0 || p[9]!=1 || get16(p+10)!=9) return 0;
    unsigned hz=get16(p+12)|(get16(p+14)<<16);
    return hz==YU_SPI_HZ && p[16]==8 && !p[17] && !p[18] && !get16(p+19);
}
