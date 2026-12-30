// SPDX-License-Identifier: MIT
// Discover the controller power state and fixed 4Kn LUN geometry.
#pragma once
#include "ScsiReadPacket.h"
static int ScanReady(Nop *c) {
    return Tables(c) && RouteExclusive(c) && R(c,CB82,0)==c->active &&
        R64(c)==(c->root|((YuDmaWord)82<<48)) && R(c,GR,0xc00)==0x352 &&
        R(c,HCI,0x50)==YU_UFS_LIST_IOVA && !R(c,HCI,0x54) && R(c,HCI,0x60)==1 &&
        !R(c,HCI,0x24) && !R(c,HCI,0x58) && !R(c,HCI,0x78) && !R(c,HCI,0x80);
}
static int ScanCommand(Nop *c,unsigned kind,unsigned lun,uint32_t lba,unsigned minimum) {
    unsigned *m=c->report+96;if(!c->memory) {m[3]|=1;return 0;}
    volatile uint8_t *data=(PUCHAR)c->memory+0x4000;
    for(unsigned attempt=0;attempt<2;attempt++) {
        if(!ScanReady(c)) {m[3]|=1;return 0;}
        if(!(c->is&1) && (R(c,HCI,0x20)&1) && !W(c,HCI,0x20,1)) {m[3]|=1;return 0;}
        unsigned bytes=0;
        if(kind==YU_SCSI_WAKE) {
            if(lun!=0xd0 || lba || minimum) {m[3]|=1;return 0;}YuUfsWakeBuild(data);
        } else {bytes=YuScsiReadBuild(data,kind,lun,lba);if(!bytes) {m[3]|=1;return 0;}}
        Barrier();c->scsi_armed=1;
        if(!W(c,HCI,0x58,1)) {m[3]|=1;return 0;}c->scsi_commands++;
        int completed=Wait(c,HCI,0x58,1,0);Barrier();
        volatile uint8_t *reply=data+YU_UFS_RESPONSE_OFFSET;
        unsigned ocs=((volatile uint32_t *)data)[2]&255;
        unsigned sense_len=(unsigned)reply[32]<<8|reply[33];
        unsigned format=reply[34]&127;
        unsigned key=sense_len>=3 && sense_len<=18 && (format==0x70 || format==0x71)?(reply[36]&15):255;
        m[28]=ocs|(unsigned)reply[6]<<8|(unsigned)reply[7]<<16|(reply[7]==2?key:0)<<24;
        if(!completed || !Tables(c) || (R(c,CB82,0x58)&~0x600u) || R(c,GR,0x48)) {m[3]|=1;return 0;}
        if(ocs || (reply[0]&63)!=0x21 || reply[2]!=lun || reply[3] ||
            (reply[6] && !(reply[6]==1 && reply[7]==2))) {m[3]|=1;return 0;}
        // A genuine power-on/reset Unit Attention may consume the first normal read.
        // Autosense already contains it; one retry only, no injected or blind retries.
        if(reply[7]==2 && key==6 && sense_len>=13 && (reply[46]==0x29 || reply[46]==0x28) && attempt==0) {c->scsi_ua++;continue;}
        uint32_t residual=YuGetBe32(reply+12);
        if(reply[7] || (reply[1]&0x40) || residual>bytes || bytes-residual<minimum ||
            (residual && !(reply[1]&0x20))) {
            m[3]|=1;
            if(reply[7]==2 && key!=255 && sense_len>=14) m[3]|=(unsigned)reply[46]<<16|(unsigned)reply[47]<<24;
            return 0;
        }
        return 1;
    }
    m[3]|=1;return 0;
}
static int ScanReadQuery(Nop *c,unsigned flag,uint32_t *value) {
    unsigned *m=c->report+96;if(flag>1 || !ScanReady(c)) {m[3]|=128;return 0;}
    if(!(c->is&1) && (R(c,HCI,0x20)&1) && !W(c,HCI,0x20,1)) {m[3]|=128;return 0;}
    volatile uint8_t *data=(PUCHAR)c->memory+0x4000;YuUfsReadQueryBuild(data,flag);
    Barrier();c->scsi_armed=1;if(!W(c,HCI,0x58,1)) {m[3]|=128;return 0;}c->scsi_commands++;
    int completed=Wait(c,HCI,0x58,1,0);Barrier();volatile uint8_t *r=data+YU_UFS_RESPONSE_OFFSET;
    unsigned ocs=((volatile uint32_t *)data)[2]&255;
    m[28]=ocs|(unsigned)r[6]<<8|(unsigned)r[12]<<16|(unsigned)r[13]<<24;
    if(!completed || ocs || (r[0]&63)!=0x36 || r[3] || r[6] || r[12]!=(flag?5:3) ||
       r[13]!=(flag?1:2) || r[14] || r[15] || !Tables(c) || (R(c,CB82,0x58)&~0x600u) || R(c,GR,0x48)) {m[3]|=128;return 0;}
    *value=YuGetBe32(r+20);m[28]=0;return 1;
}
static int ScanPowerReady(Nop *c) {
    unsigned *m=c->report+96;uint32_t power,init;
    if(!ScanReadQuery(c,0,&power)) return 0;
    m[4]|=1024;m[29]=(m[29]&~0xff00u)|((power<=255?power:255)<<8);
    // Wire bCurrentPowerMode is 11/22/33, unlike Linux's internal enum 1/2/3.
    // Non-power QUERY can fail outside ACTIVE; resume before reading fDeviceInit.
    if(power==0x22 || power==0x33) {
        m[4]|=2048; // Measured stable SLEEP/POWERDOWN, never transition/deepsleep/reset.
        if(!ScanCommand(c,YU_SCSI_WAKE,0xd0,0,0) || !ScanReadQuery(c,0,&power)) return 0;
        if(power!=0x11) {m[3]|=256;return 0;}m[4]|=4096;
    }
    if(power!=0x11) {m[3]|=256;return 0;}
    if(!ScanReadQuery(c,1,&init)) return 0;
    if(init>1) {m[3]|=256;return 0;}m[4]|=512;if(init) m[4]|=256;
    if(init) {m[3]|=256;return 0;} // Never SET fDeviceInit or alter any persistent attribute.
    return 1;
}
#ifndef YU_UFS_EFI
static int ScanDiscover(Nop *c) {
    // Measured LUN sizes, in 4 KiB sectors, for the 128 GB variant.
    static const uint32_t blocks[6]={30830592U,3072U,3072U,2048U,378880U,16384U};
    unsigned *m=c->report+96;volatile uint8_t *data=(PUCHAR)c->memory+0x4000+YU_UFS_DATA_OFFSET;
    if(!ScanPowerReady(c)) return 0;
    for(unsigned lun=0;lun<6;lun++) {
        m[29]=(m[29]&~255u)|lun;
        if(!ScanCommand(c,YU_SCSI_INQUIRY,lun,0,36) || (data[0]&0x7f) || data[2]<5 || data[4]<31) {m[3]|=4;return 0;}
        m[20+lun]|=1;
        if(!ScanCommand(c,YU_SCSI_CAPACITY,lun,0,8) || YuGetBe32(data+4)!=4096 ||
            YuGetBe32(data)!=blocks[lun]-1) {m[3]|=8;return 0;}
        m[8+2*lun]=YuGetBe32(data)+1;m[9+2*lun]=0;m[20+lun]|=2;
    }
    // Normal LUN0 target after INQUIRY/CAPACITY, as used by the SCSI scan path.
    if(!ScanCommand(c,YU_SCSI_REPORT_LUNS,0,0,56) || YuGetBe32(data)!=48) {m[3]|=2;return 0;}
    unsigned mask=0;
    for(unsigned i=0;i<6;i++) {
        volatile uint8_t *entry=data+8+i*8;unsigned lun=entry[1];
        if(entry[0] || lun>=6 || (mask&(1u<<lun))) {m[3]|=2;return 0;}
        for(unsigned j=2;j<8;j++) if(entry[j]) {m[3]|=2;return 0;}
        mask|=1u<<lun;
    }
    m[4]=(m[4]&~63u)|mask;
    return mask==63;
}
#endif
