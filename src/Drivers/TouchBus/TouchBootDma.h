// SPDX-License-Identifier: BSD-2-Clause
// One bounded external SPI exchange. Rings are released before reuse.
#pragma once
static void YuTouchBootDma(const YuNopIo *io,YuNopResult *r) {
    if (r->phase!=3 || r->status || !r->config_captured || r->started!=3 ||
        r->boot_length<2 || r->boot_length>YU_BOOT_MAX_WIRE || !YuSpiPinsClaim(io,r)) {r->status|=1;return;}
    io->barrier();r->phase=4;
    if (!YuNopWrite(io,r,0xa12000,0x40000040) || !YuNopWrite(io,r,0xa12008,YU_SPI_RX_BASE+16)) return;
    for (unsigned i=0;i<100;i++) {
        if (!YuNopRead(io,r,0xa11010,&r->ev_rp)) return;
        if (r->ev_rp==YU_SPI_EV_BASE+48) break;
        if (r->ev_rp<YU_SPI_EV_BASE+16 || r->ev_rp>YU_SPI_EV_BASE+48 || (r->ev_rp&15)) {r->status|=4;return;}
        io->control->delay_ms(1);
    }
    if (r->ev_rp!=YU_SPI_EV_BASE+48) {r->status|=8;r->timeouts++;return;}
    unsigned mask=0;io->barrier();
    for (unsigned slot=0;slot<2;slot++) {
        unsigned *event=r->spi_events[0]+4*slot;
        for (unsigned word=0;word<4;word++) if (io->load(YU_SPI_EV_RING_WORD+4+4*slot+word,event+word)) {r->status|=2;return;}
        unsigned channel=event[3]>>24;
        if (channel>1 || (mask&(1U<<channel)) || event[1] ||
            event[0]!=(channel?YU_SPI_RX_BASE:0x40000030U) ||
            event[2]!=(0x02000000|r->boot_length) || (event[3]&0xffffff)!=0x00220003) {r->status|=4;return;}
        mask|=1U<<channel;
    }
    if (mask!=3 || !YuNopRead(io,r,0xa10010,&r->rp_after) || r->rp_after!=0x40000040 ||
        !YuNopRead(io,r,0xa10018,&r->wp_after) || r->wp_after!=0x40000040 ||
        !YuNopRead(io,r,0xa10090,&r->rx_rp) || r->rx_rp!=YU_SPI_RX_BASE+16 || !YuSpiDmaIdle(io,r)) {r->status|=4;return;}
    unsigned crc=~0U;
    for (unsigned i=0;i<(r->boot_length+3)/4;i++) {
        unsigned value=0;if (io->load(YU_BOOT_RX_WORD+i,&value)) {r->status|=2;return;}
        if (i<11) r->boot_rx[i]=value;
        for (unsigned b=0;b<4 && 4*i+b<r->boot_length;b++) crc=YuDataCrc(crc,(value>>(8*b))&255);
    }
    r->boot_crc=~crc;r->spi_completed=r->event_captured=1;
    YuSpiDmaCheck(io,r);
}
