// SPDX-License-Identifier: BSD-2-Clause
// Limit MMIO to the resources assigned to the controller.
// Included after caller-owned State, Regions and Maps; no raw host addresses.
static volatile ULONG *Reg(unsigned a,unsigned width) {
    if (!a || (a&(width-1))) return NULL;
    for (unsigned i=0;i<RTL_NUMBER_OF(Regions);i++)
        if (Maps[i] && a>=Regions[i].base && a-Regions[i].base<=Regions[i].size-width)
            return (volatile ULONG *)((PUCHAR)Maps[i]+a-Regions[i].base);
    return NULL;
}
static unsigned Read(unsigned a,unsigned *v) {
    *v=0;State.reads++;
    volatile ULONG *p=Reg(a,4);
    if (!p) return 1;
    *v=READ_REGISTER_ULONG(p);
    return 0;
}
static unsigned Write(unsigned a,unsigned v) {
    int allowed=0;
    if (State.clockHeld) for (unsigned i=0;i<4;i++)
        if (a==YU_SPI_PINS+YU_PAGE*i &&
            (v==YuSpiTouchPinBase(i) || v==YuSpiMux(YuSpiTouchPinBase(i)))) allowed=1;
    unsigned irq_status=0;
    if (a==YU_SPI_PAGE+Y_CLEAR && v==0x0c000081) irq_status=YU_SPI_PAGE+Y_EVENTS;
    if (a==YU_SPI_PAGE+0x648 && v==0x0c000000) irq_status=YU_SPI_PAGE+0x640;
    if ((a==YU_SPI_PAGE+0xc44 || a==YU_SPI_PAGE+0xd44) && v && v<=3) irq_status=a-4;
    if (irq_status && State.clockHeld && State.nop.safe) {
        unsigned got=0,busy=0,tx=0,rx=0;
        if (!Read(irq_status,&got) && got==v && !Read(YU_SPI_PAGE+Y_BUSY,&busy) && !(busy&YU_BUSY_MASK) &&
            !Read(0xa10000,&tx) && ((tx>>20)&15)==1 && !Read(0xa10080,&rx) && ((rx>>20)&15)==1) allowed=1;
    }
    // CONFIG0 is interpreted by GPI. CPU SPI writes only restore snapshots.
    if (State.clockHeld && State.nop.safe) {
        for (unsigned i=0;i<State.savedCount;i++)
            if (a==YU_SPI_PAGE+yu_spi_config_offsets[i] && v==State.saved[i]) allowed=1;
    }
    if (a==YU_GCC_VOTE+YU_GCC_VOTE_OFF) {
        unsigned previous=0;
        if (!Read(a,&previous) && !((previous^v)&~YU_SE4)) allowed=1;
    }
    if (a>=0xa10000 && a<0xa14000) {
        for (unsigned i=0;i<YU_RING_FIELDS;i++) if (a==yu_ring_addr[i]) allowed=1;
        allowed|=(a==YU_CTL_CH_CMD && (v==0 || v==1 || v==0x0a000000 || v==0x0a000001 ||
            v==0x01000000 || v==0x01000001 || v==0x02000000 || v==0x02000001 ||
            v==0x09000000 || v==0x09000001)) ||
            (a==YU_CTL_EV_CMD && (v==0 || v==0x0a000000)) ||
            (a==YU_CTL_CH_CLR && (v==1 || v==2 || v==3)) || (a==YU_CTL_EV_CLR && v==1) ||
            (a==YU_CTL_INTSET && v<=1) ||
            (a==0xa12100 && v==YU_SPI_EV_BASE+0x7f0) || (a==0xa130c0 && v==1);
        allowed|=(a==0xa12000 && v==0x40000020);
        allowed|=(a==0xa12000 && v==0x40000040) || (a==0xa12008 && v==YU_SPI_RX_BASE+16);
    }
    volatile ULONG *p=allowed?Reg(a,4):NULL;
    if (!p) return 1;
    State.writes++;WRITE_REGISTER_ULONG(p,v);return 0;
}
static VOID Delay(unsigned ms) {
    if (!ms) return;
    // Preserve the requested minimum delay without rounding each1ms poll up
    // to the ordinary clock tick. All callers and teardown hold the same Lock.
    ExSetTimer(State.delayTimer,-(LONGLONG)ms*10000,0,NULL);
    KeWaitForSingleObject(State.delayTimer,Executive,KernelMode,FALSE,NULL);
}
static unsigned Load(unsigned index,unsigned *v) {
    *v=0;
    if (!State.memory || index>=4096) return 1;
    *v=((volatile unsigned *)((PUCHAR)State.memory+0x4000))[index];return 0;
}
static unsigned Store(unsigned index,unsigned v) {
    if (!State.memory || index>=4096) return 1;
    ((volatile unsigned *)((PUCHAR)State.memory+0x4000))[index]=v;return 0;
}
static VOID Barrier(VOID) {__asm__ volatile("dsb sy" ::: "memory");}
