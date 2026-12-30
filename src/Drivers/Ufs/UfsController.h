// SPDX-License-Identifier: MIT
// Shared HCI initialization and handoff for UEFI and Storport.
#pragma once
#include "../TouchBus/OwnedDma.h"
#include "NopPacket.h"
enum {GCC,HCI,GR,CB0,CB82,MEMPHY,REGIONS};
static const unsigned Bases[]={0x177000,0x1d84000,0x15000000,0x15080000,0x150d2000,0x19e000};
static const unsigned Sizes[]={4096,4096,8192,4096,4096,4096};
typedef struct {
    PUCHAR maps[REGIONS];PVOID memory;YuDmaWord root,ttbr;
    unsigned ready,once,saved,dirty,held,reads,writes,phase,errors,flags;
    unsigned lo,hi,run,ie,is,route,smr,sctlr,cbar,cba2r,tcr2,tcr,mair,active;
    unsigned report[128],clock[32],mode,step,scsi_commands,scsi_armed,scsi_blocks,scsi_ua;
    unsigned trace_regions;
} Nop;
static unsigned Crc(const void *p,unsigned bytes) {
    unsigned crc=~0u;
    for(unsigned i=0;i<bytes;i++) {crc^=((const unsigned char *)p)[i];
        for(unsigned j=0;j<8;j++) crc=(crc>>1)^(0xedb88320u&(0u-(crc&1)));}
    return ~crc;
}
static void Barrier(void) {__asm__ volatile("dsb sy" ::: "memory");}
static unsigned R(Nop *c,unsigned region,unsigned offset) {
    if(!(c->trace_regions&(1u<<region))) {
        if(!YU_MARK(0x80+region,Bases[region]+offset)) return 0;
        c->trace_regions|=1u<<region;
    }
    c->reads++;return READ_REGISTER_ULONG((PULONG)(c->maps[region]+offset));
}
static YuDmaWord R64(Nop *c) {
    c->reads++;return READ_REGISTER_ULONG64((PULONG64)(c->maps[CB82]+0x20));
}
static int W(Nop *c,unsigned region,unsigned offset,unsigned value) {
    if(!YU_MARK(0x400000|(region<<12)|offset,value)) return 0;
    int allow=0;
    if(!c->saved) return 0;
    if(region==HCI) {
        if(offset==0x24 && (value==0 || value==c->ie)) allow=1;
        if(offset==0x50 && (value==YU_UFS_LIST_IOVA || value==c->lo)) allow=1;
        if(offset==0x54 && (value==0 || value==c->hi)) allow=1;
        if(offset==0x60 && YuUfsRunAllowed(c->run,c->phase,value)) allow=1;
        if(offset==0x58 && value==1 && c->phase==7) allow=1;
        if(offset==0x58 && value==1 && c->phase==9 && c->mode==6 && c->scsi_armed && c->scsi_commands<128) {
            allow=1;c->scsi_armed=0;
        }
        if(offset==0x20 && value==1 && c->phase>=8 && !(c->is&1) && !R(c,HCI,0x58)) allow=1;
    }
    if(region==GR) {
        if(offset==0xc00 && (value==0x352 || value==c->route)) allow=1;
        if(offset==0x1148 && (value==0x1f300 || value==c->cbar)) allow=1;
        if(offset==0x1948 && (value==1 || value==c->cba2r)) allow=1;
    }
    if(region==CB82) {
        if(offset==0 && (value==c->sctlr || value==c->active)) allow=1;
        if(offset==0x10 && (value==YU_DMA_TCR2 || value==c->tcr2)) allow=1;
        if(offset==0x30 && (value==YU_DMA_TCR || value==c->tcr)) allow=1;
        if(offset==0x38 && (value==YU_DMA_MAIR0 || value==c->mair)) allow=1;
        if(offset==0x610 && value==82) allow=1;
        if(offset==0x7f0 && value==0) allow=1;
    }
    if(!allow) {c->errors|=8;return 0;}
    c->writes++;WRITE_REGISTER_ULONG((PULONG)(c->maps[region]+offset),value);return 1;
}
static int Set(Nop *c,unsigned region,unsigned offset,unsigned value,unsigned ignored) {
    if(!W(c,region,offset,value)) return 0;
    Barrier();
    if((R(c,region,offset)^value)&~ignored) {c->errors|=8;return 0;}
    return 1;
}
static int Set64(Nop *c,YuDmaWord value) {
    if(!c->saved || (value!=c->ttbr && value!=(c->root|((YuDmaWord)82<<48)))) {c->errors|=8;return 0;}
    c->writes++;WRITE_REGISTER_ULONG64((PULONG64)(c->maps[CB82]+0x20),value);Barrier();
    if(R64(c)!=value) {c->errors|=8;return 0;}return 1;
}
static void Delay(void) {
    LARGE_INTEGER delay;delay.QuadPart=-10000;KeDelayExecutionThread(KernelMode,FALSE,&delay);
}
static int Wait(Nop *c,unsigned region,unsigned offset,unsigned mask,unsigned value) {
    ULONGLONG until=KeQueryInterruptTime()+20000000ULL;
    do {if((R(c,region,offset)&mask)==value) return 1;Delay();} while(KeQueryInterruptTime()<until);
    c->errors|=16;return 0;
}
static int Sync(Nop *c) {
    Barrier();
    return W(c,CB82,0x610,82) && W(c,CB82,0x7f0,0) && Wait(c,CB82,0x7f4,1,0);
}
static int Tables(Nop *c) {
    return c->memory && YuOwnedDmaVerify(c->memory,c->root,YU_OWNED_DMA_BYTES) &&
        Crc(c->memory,0x3000)==c->report[11];
}
#include "LinkWake.h"
static int Preflight(Nop *c) {
    if(R(c,GCC,0)&1 || !(R(c,GCC,4)&0x80000000u) ||
       (R(c,GCC,0x18)&0x80000001u)!=1 || (R(c,GCC,0x28)&0x80000001u)!=1 ||
       (R(c,GCC,0xf4)&0x80000001u)!=1) return 0;
    const unsigned functional[]={0x6c,0x7c,0xbc,0x2c,0x30,0xd8};
    for(unsigned i=0;i<6;i++) if((R(c,GCC,functional[i])&0x80000001u)!=1) return 0;
    if(!(R(c,MEMPHY,0)&0x80000000u)) return 0;
    // HCI is mapped only after the already confirmed GCC gate succeeds.
    if(!c->maps[HCI]) return 0;
    c->report[58]=R(c,HCI,0);c->report[59]=R(c,HCI,0x30);
    if(c->report[58]!=0xd5c7031f || R(c,HCI,8)!=0x400 || R(c,HCI,0x34)!=1 ||
       (c->report[59]&15)!=15 || R(c,HCI,0x300) || R(c,HCI,0x58) ||
       R(c,HCI,0x78) || R(c,HCI,0x80)) return 0;
    c->is=R(c,HCI,0x20);c->report[60]=c->is;
    if(R(c,GR,0)!=0x2a0406 || R(c,GR,0x20)!=0x4c017e85 ||
       R(c,GR,0x24)!=0x60000053 || R(c,GR,0x28)!=0x5111 || R(c,GR,0x48)) return 0;
    unsigned matches=0,users=0;
    for(unsigned slot=0;slot<133;slot++) {
        unsigned smr=R(c,GR,0x800+4*slot),s2cr=R(c,GR,0xc00+4*slot);
        if(!(smr&0x80000000u)) continue;
        if(((s2cr>>16)&3)==0 && (s2cr&255)==82) users++;
        if(!((smr^0x60)&0x7fff&~((smr>>16)&0x7fff))) matches++;
    }
    c->smr=R(c,GR,0x800);c->route=R(c,GR,0xc00);c->sctlr=R(c,CB82,0);
    if(matches!=1 || users || c->smr!=0x80000060 || c->route ||
       (c->sctlr&1) || (R(c,CB0,0)&1)) return 0;
    c->report[38]=R(c,CB82,0x58);c->report[40]=R(c,GR,0x48);
    if(c->report[38]&~0x600u || c->report[40]) return 0;
    c->lo=R(c,HCI,0x50);c->hi=R(c,HCI,0x54);c->run=R(c,HCI,0x60);c->ie=R(c,HCI,0x24);
    // EFI hands off a drained, stopped list; standalone ABL starts with RUN=1.
    if(c->run!=1 && c->run!=0) return 0;
    c->cbar=R(c,GR,0x1148);c->cba2r=R(c,GR,0x1948);
    c->tcr2=R(c,CB82,0x10);c->tcr=R(c,CB82,0x30);c->mair=R(c,CB82,0x38);c->ttbr=R64(c);
    c->active=(c->sctlr&~0x1d1u)|0x27;
    c->report[17]=c->lo;c->report[18]=c->hi;c->report[19]=c->run;c->report[20]=c->ie;
    c->report[21]=c->smr;c->report[22]=c->route;c->report[23]=c->sctlr;
    c->saved=1;c->flags|=1;return 1;
}
static int RouteExclusive(Nop *c) {
    unsigned matches=0;
    if(R(c,GR,0x800)!=c->smr) return 0;
    unsigned route=R(c,GR,0xc00);
    if(route!=c->route && route!=0x352) return 0;
    for(unsigned slot=0;slot<133;slot++) {
        unsigned smr=R(c,GR,0x800+4*slot),s2cr=R(c,GR,0xc00+4*slot);
        if(!(smr&0x80000000u)) continue;
        if(!((smr^0x60)&0x7fff&~((smr>>16)&0x7fff))) matches++;
        if(slot && ((s2cr>>16)&3)==0 && (s2cr&255)==82) return 0;
    }
    return matches==1;
}
static int RestoreExpected(Nop *c) {
    unsigned base=R(c,HCI,0x50),upper=R(c,HCI,0x54),bank=R(c,CB82,0);
    return RouteExclusive(c) && (base==c->lo || base==YU_UFS_LIST_IOVA) &&
        (upper==c->hi || upper==0) && (bank==c->sctlr || bank==c->active);
}
static int RestoreStop(Nop *c) {
    unsigned *w=c->report;if(!c->dirty) return 1;
    if(!RestoreExpected(c)) return 0;
    if(!Set(c,HCI,0x60,0,0) || !Wait(c,HCI,0x60,1,0) || R(c,HCI,0x58)) return 0;
    w[44]|=1;return 1;
}
static int RestoreAck(Nop *c) {
    unsigned *w=c->report;if(!c->dirty) return 1;
    if(!RestoreExpected(c) || R(c,HCI,0x60) || R(c,HCI,0x58)) return 0;
    if(c->phase>=8 && !(c->is&1) && (R(c,HCI,0x20)&1) && !W(c,HCI,0x20,1)) return 0;
    w[61]=R(c,HCI,0x20);return !((w[61]^c->is)&1);
}
static int RestoreSleep(Nop *c) {
    if(c->dirty && (!RestoreExpected(c) || R(c,HCI,0x60) || R(c,HCI,0x58))) return 0;
    // Keep private DMA RAM and SMMU live until the physical link is quiescent.
    if(c->report[92] && !c->report[93]) LinkRestore(c);
    if(c->report[92] && !c->report[93]) return 0;
    return 1;
}
static void NopInit(Nop *c,unsigned lo,unsigned hi) {
    unsigned *w=c->report;c->once=1;
    w[0]=0x4e555059;w[1]=2;w[2]=256;w[5]=lo;w[6]=hi;c->phase=1;
    LinkInit(c,lo,hi);
}
static int NopAllocate(Nop *c) {
    unsigned *w=c->report;c->phase=3;
    // The caller owns the common buffer throughout controller use.
    if(!c->memory || !c->root) return 0;
    w[8]=(unsigned)c->root;w[9]=(unsigned)(c->root>>32);w[10]=YU_OWNED_DMA_BYTES;
    if(!YuOwnedDmaBuild(c->memory,c->root,YU_OWNED_DMA_BYTES)) {c->errors|=128;return 0;}
    w[11]=Crc(c->memory,0x3000);if(!Tables(c)) {c->errors|=128;return 0;}
    YuUfsNopBuild((PUCHAR)c->memory+0x4000);Barrier();c->phase=4;return 1;
}
static int NopRoute(Nop *c) {
    c->dirty=1;
    if(!Set(c,HCI,0x60,0,0) || !Wait(c,HCI,0x60,1,0) || R(c,HCI,0x58) || !Set(c,HCI,0x24,0,0)) return 0;
    c->phase=5;
    if(!Set(c,GR,0x1948,1,0) || !Set(c,GR,0x1148,0x1f300,0) ||
       !Set(c,CB82,0x10,YU_DMA_TCR2,0x60) || !Set(c,CB82,0x30,YU_DMA_TCR,0) ||
       !Set64(c,c->root|((YuDmaWord)82<<48)) || !Set(c,CB82,0x38,YU_DMA_MAIR0,0) ||
       !Sync(c) || !Set(c,CB82,0,c->active,0)) return 0;
    c->flags|=2;c->report[24]=R(c,CB82,0);c->phase=6;
    if(!RouteExclusive(c) || R(c,GR,0xc00)!=c->route || !Set(c,GR,0xc00,0x352,0)) return 0;
    c->flags|=4;return 1;
}
static int NopList(Nop *c) {
    if(!Set(c,HCI,0x50,YU_UFS_LIST_IOVA,0) || !Set(c,HCI,0x54,0,0)) return 0;
    c->flags|=8;c->phase=7;
    return Set(c,HCI,0x60,1,0) && !R(c,HCI,0x58) && Tables(c);
}
static int NopSubmit(Nop *c) {
    Barrier();if(!W(c,HCI,0x58,1)) return 0;
    c->flags|=16;c->phase=8;
    if(!Wait(c,HCI,0x58,1,0)) return 0;
    Barrier();c->flags|=32;c->phase=9;
    volatile unsigned *snapshot=(volatile unsigned *)((PUCHAR)c->memory+0x4000);
    YU_MARK(0x90,snapshot[2]);
    for(unsigned i=0;i<4;i++) YU_MARK(0x91+i,snapshot[YU_UFS_RESPONSE_OFFSET/4+i]);
    YU_MARK(0x95,R(c,CB82,0x58));YU_MARK(0x96,R(c,CB82,0x60));
    YU_MARK(0x97,R(c,CB82,0x68));YU_MARK(0x98,R(c,HCI,0x20));
    if(YuUfsNopResponse((PUCHAR)c->memory+0x4000)) c->flags|=64;else c->errors|=32;
    return !!(c->flags&64);
}
#include "ScsiDiscovery.h"
