// SPDX-License-Identifier: BSD-2-Clause
// GPII0 allocation, completion and release.
#pragma once
typedef struct {
    unsigned (*read)(unsigned,unsigned *);
    unsigned (*write)(unsigned,unsigned);
    void (*delay_ms)(unsigned);
} YuControlIo;
typedef struct {
    unsigned status,phase,reads,writes,traps,fault,attempted,allocated,released,safe,cleanup,timeouts;
    unsigned before[3],active[3],after[3],polls[3],irq_before[2],irq_after[2],masks[3];
    unsigned base_nonzero,acks;
    unsigned intset[3],irq_attempted,type_irq[2];
} YuControlResult;
#define YU_CTL_CH_CMD 0xa13008U
#define YU_CTL_EV_CMD 0xa13010U
#define YU_CTL_CH_IRQ 0xa13090U
#define YU_CTL_EV_IRQ 0xa13094U
#define YU_CTL_CH_CLR 0xa130a0U
#define YU_CTL_EV_CLR 0xa130a4U
#define YU_CTL_INTSET 0xa13180U
#define YU_CTL_TYPE_IRQ 0xa13080U
static int YuControlRead(const YuControlIo *io,YuControlResult *r,unsigned a,unsigned *v) {
    r->reads++;
    if (!io->read(a,v)) return 1;
    r->status|=2;r->traps++;if (!r->fault) r->fault=a;return 0;
}
static int YuControlWrite(const YuControlIo *io,YuControlResult *r,unsigned a,unsigned v) {
    r->writes++;
    if (!io->write(a,v)) return 1;
    r->status|=2;r->traps++;if (!r->fault) r->fault=a;return 0;
}
static int YuControlAck(const YuControlIo *io,YuControlResult *r,unsigned channel) {
    unsigned a=channel==2?YU_CTL_EV_IRQ:YU_CTL_CH_IRQ;
    unsigned clear=channel==2?YU_CTL_EV_CLR:YU_CTL_CH_CLR;
    unsigned bit=channel==1?2:1,irq=0;
    if (!YuControlRead(io,r,a,&irq)) return 0;
    if (irq&~(channel==2?1U:3U)) {r->status|=16;return 0;}
    if (!(irq&bit)) return 1;
    if (!YuControlWrite(io,r,clear,bit) || !YuControlRead(io,r,a,&irq)) return 0;
    r->acks++;
    if (irq&bit) {r->status|=16;return 0;}
    return 1;
}
static int YuControlPoll(const YuControlIo *io,YuControlResult *r,unsigned channel,
                         unsigned wanted,unsigned need_irq,unsigned *last) {
    static const unsigned ctx[]={0xa10000,0xa10080,0xa11000};
    for (unsigned i=0;i<100;i++) {
        r->polls[channel]++;
        if (!YuControlRead(io,r,ctx[channel],last)) return 0;
        unsigned state=(*last>>20)&15;
        if (state==wanted) {
            if (!need_irq) return 1;
            unsigned irq=0;
            if (!YuControlRead(io,r,channel==2?YU_CTL_EV_IRQ:YU_CTL_CH_IRQ,&irq)) return 0;
            if (irq&(channel==1?2U:1U)) return 1;
        }
        if (state!=0 && state!=1) {r->status|=4;return 0;}
        io->delay_ms(1);
    }
    r->timeouts++;r->status|=8;return 0;
}
static void YuControlRelease(const YuControlIo *io,YuControlResult *r) {
    if (r->phase==6) return;
    static const unsigned ctx[]={0xa10000,0xa10080,0xa11000};
    static const unsigned order[]={2,0,1};
    r->phase=5;
    // Even an ambiguous ALLOC is followed by DE_ALLOC. A channel previously
    // observed free also needs a fresh completion IRQ to prove the queue ran.
    for (unsigned n=3;n;n--) {
        unsigned c=order[n-1];if (!(r->attempted&(1U<<c))) continue;
        if (c==2 && (r->released&3)!=(r->attempted&3)) {r->cleanup|=4;continue;}
        unsigned current=0;
        if (!YuControlRead(io,r,ctx[c],&current) || !YuControlAck(io,r,c)) {
            r->cleanup|=1U<<c;continue;
        }
        if (((current>>20)&15)>1) {r->status|=4;r->cleanup|=1U<<c;continue;}
        unsigned need_irq=((current>>20)&15)==0;
        unsigned command=0x0a000000U|(c==1?1:0);
        if (!YuControlWrite(io,r,c==2?YU_CTL_EV_CMD:YU_CTL_CH_CMD,command) ||
            !YuControlPoll(io,r,c,0,need_irq,&r->after[c]) || !YuControlAck(io,r,c)) {
            r->cleanup|=1U<<c;continue;
        }
        r->released|=1U<<c;
    }
    // Check all three resources, including a channel that was never allocated.
    for (unsigned c=0;c<3;c++) {
        if (!YuControlRead(io,r,ctx[c],&r->after[c]) || ((r->after[c]>>20)&15)) r->cleanup|=1U<<c;
    }
    if (!YuControlRead(io,r,YU_CTL_CH_IRQ,&r->irq_after[0]) ||
        !YuControlRead(io,r,YU_CTL_EV_IRQ,&r->irq_after[1]) ||
        r->irq_after[0] || r->irq_after[1]) r->cleanup|=8;
    if (!YuControlRead(io,r,YU_CTL_TYPE_IRQ,&r->type_irq[1]) || r->type_irq[1]) r->cleanup|=8;
    // Restore the inherited type only after every resource and pending source
    // is released. An unsafe path retains IRQ mode until the hardware reset.
    if (!r->cleanup && r->released==r->attempted && r->irq_attempted) {
        if (!YuControlWrite(io,r,YU_CTL_INTSET,r->intset[0])) r->cleanup|=16;
    }
    if (!YuControlRead(io,r,YU_CTL_INTSET,&r->intset[2])) r->cleanup|=16;
    if (!r->cleanup && r->intset[2]!=r->intset[0]) {r->status|=4;r->cleanup|=16;}
    if (r->cleanup || r->released!=r->attempted) r->status|=32;
    r->safe=!r->cleanup && r->released==r->attempted;r->phase=6;
}
static void YuControlAcquire(const YuControlIo *io,YuControlResult *r) {
    for (unsigned i=0;i<sizeof(*r);i++) ((unsigned char *)r)[i]=0;
    r->safe=1;r->phase=1;
    // Firmware checked USFCFG and installed exact, permanent translations.
    // The controller can only see the ASID81 bank and must verify it again.
    if (!YuTouchActive()) {r->status=1;return;}
    static const unsigned ctx[]={0xa10000,0xa10080,0xa11000};
    for (unsigned c=0;c<3;c++) for (unsigned word=0;word<4;word++) {
        unsigned value=0;
        if (!YuControlRead(io,r,ctx[c]+4*word,&value)) return;
        if (!word) r->before[c]=value;
        if (value) r->base_nonzero|=1U<<c;
    }
    if (!YuControlRead(io,r,YU_CTL_CH_IRQ,&r->irq_before[0]) ||
        !YuControlRead(io,r,YU_CTL_EV_IRQ,&r->irq_before[1])) return;
    static const unsigned masks[]={0xa13088,0xa13098,0xa1309c};
    for (unsigned i=0;i<3;i++) if (!YuControlRead(io,r,masks[i],&r->masks[i])) return;
    if (!YuControlRead(io,r,YU_CTL_INTSET,&r->intset[0]) ||
        !YuControlRead(io,r,YU_CTL_TYPE_IRQ,&r->type_irq[0])) return;
    if (r->base_nonzero || r->irq_before[0] || r->irq_before[1] ||
        r->type_irq[0] || r->intset[0]>1) {r->status|=1;return;}
    // The pinned vendor driver selects IRQ (INTSET=1) before allocation.
    // Leaving the reset MSI selection can emit writes to an undefined target.
    r->intset[1]=r->intset[0];
    if (!r->intset[0]) {
        r->irq_attempted=1;r->safe=0;
        if (!YuControlWrite(io,r,YU_CTL_INTSET,1) ||
            !YuControlRead(io,r,YU_CTL_INTSET,&r->intset[1])) goto cleanup;
        if (r->intset[1]!=1) {r->status|=4;goto cleanup;}
    }
    static const unsigned order[]={2,0,1};
    for (unsigned n=0;n<3;n++) {
        unsigned c=order[n];r->phase=2+n;r->attempted|=1U<<c;r->safe=0;
        if (!YuControlWrite(io,r,c==2?YU_CTL_EV_CMD:YU_CTL_CH_CMD,c==1?1:0) ||
            !YuControlPoll(io,r,c,1,0,&r->active[c])) break;
        r->allocated|=1U<<c;
        if (!YuControlAck(io,r,c)) break;
    }
    return;
cleanup:
    YuControlRelease(io,r);
}
