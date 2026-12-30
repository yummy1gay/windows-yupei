// SPDX-License-Identifier: BSD-2-Clause
// Retire observed completion sources. Preserve the measured masked raw RX bit.
#pragma once
static void YuTouchBootIrq(const YuNopIo *io,YuNopResult *r,unsigned *remaining,unsigned *data) {
    static const unsigned offsets[]={0xc40,0xd40,0x640,0x644,0x614,0xe1c};
    static const unsigned fields[]={0,1,4,5,6,8};
    for (unsigned i=0;i<12;i++) data[i]=0;
    *remaining=~0U;
    for (unsigned i=0;i<6;i++) {
        if (!YuNopRead(io,r,YU_SPI_PAGE+offsets[i],data+fields[i])) return;
        data[11]|=1U<<fields[i];
    }
    if (!YuNopRead(io,r,YU_SPI_PAGE+Y_EVENTS,&r->boot_events)) return;
    if (r->boot_events && (r->boot_events!=0x0c000081 ||
        !YuNopWrite(io,r,YU_SPI_PAGE+Y_CLEAR,r->boot_events))) goto failed;
    if (!YuNopRead(io,r,YU_SPI_PAGE+Y_EVENTS,data+9)) return;
    data[11]|=1U<<9;
    if ((data[0]|data[1])&~3U) goto failed;
    for (unsigned i=0;i<2;i++) {
        unsigned address=YU_SPI_PAGE+(i?0xd40:0xc40);
        if (data[i] && !YuNopWrite(io,r,address+4,data[i])) return;
        if (!YuNopRead(io,r,address,data+2+i)) return;
        data[11]|=1U<<(2+i);
        if (data[2+i]) goto failed;
    }
    if (data[4] && (data[4]!=0x0c000000 || !YuNopWrite(io,r,YU_SPI_PAGE+0x648,data[4]))) goto failed;
    if (!YuNopRead(io,r,YU_SPI_PAGE+0x640,data+7)) return;
    data[11]|=1U<<7;
    if (data[7]) goto failed;
    for (unsigned i=0;i<10;i++) {
        data[10]++;
        if (!YuNopRead(io,r,YU_SPI_PAGE+Y_EVENTS,remaining)) return;
        if (!*remaining) return;
        if (*remaining==0x80 && data[6]==0x33c0007e && data[5]==0x03001e36 && !data[8]) return;
        io->control->delay_ms(1);
    }
failed:
    YuNopRead(io,r,YU_SPI_PAGE+Y_EVENTS,remaining);r->status|=4;
}
