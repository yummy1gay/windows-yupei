// SPDX-License-Identifier: MIT
// Closed data-IN, read-only QUERY and fixed no-data SSU; no caller CDB/data-out.
#pragma once
#include "NopPacket.h"
enum {YU_SCSI_REPORT_LUNS,YU_SCSI_INQUIRY,YU_SCSI_CAPACITY,YU_SCSI_GPT,YU_SCSI_WAKE};
#define YU_UFS_DATA_OFFSET 0x2000U
#define YU_UFS_DATA_IOVA 0x40002000U
static inline void YuPutBe32(volatile uint8_t *p,uint32_t v) {
    for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(24-8*i));
}
static inline uint32_t YuGetBe32(const volatile uint8_t *p) {
    return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
}
static inline unsigned YuScsiReadBuild(volatile uint8_t *data,unsigned kind,unsigned lun,uint32_t lba) {
    if(kind>YU_SCSI_GPT || lun>5 || (kind==YU_SCSI_REPORT_LUNS && lun) || (kind!=YU_SCSI_GPT && lba)) return 0;
    const unsigned sizes[]={256,96,8,4096};unsigned bytes=sizes[kind];
    YuUfsNopBuild(data);volatile uint32_t *trd=(volatile uint32_t *)data;
    trd[0]=0x15000000;trd[7]=(256U<<16)|1U; // DD=IN; one fixed PRDT entry at UCD+1024.
    volatile uint32_t *prd=(volatile uint32_t *)(data+0x1400);
    prd[0]=YU_UFS_DATA_IOVA;prd[1]=0;prd[2]=0;prd[3]=bytes-1;
    volatile uint8_t *cmd=data+0x1000,*cdb=cmd+16;
    cmd[0]=1;cmd[1]=0x40;cmd[2]=(uint8_t)lun;cmd[3]=0;YuPutBe32(cmd+12,bytes);
    if(kind==YU_SCSI_REPORT_LUNS) {cdb[0]=0xa0;YuPutBe32(cdb+6,bytes);}
    if(kind==YU_SCSI_INQUIRY) {cdb[0]=0x12;cdb[4]=(uint8_t)bytes;}
    if(kind==YU_SCSI_CAPACITY) cdb[0]=0x25;
    if(kind==YU_SCSI_GPT) {cdb[0]=0x28;YuPutBe32(cdb+2,lba);cdb[8]=1;}
    return bytes;
}
static inline void YuUfsReadQueryBuild(volatile uint8_t *data,unsigned flag) {
    YuUfsNopBuild(data);volatile uint8_t *cmd=data+0x1000;
    cmd[0]=0x16;cmd[5]=1;cmd[12]=flag?5:3;cmd[13]=flag?1:2;
}
static inline void YuUfsWakeBuild(volatile uint8_t *data) {
    YuUfsNopBuild(data);volatile uint8_t *cmd=data+0x1000;
    cmd[0]=1;cmd[2]=0xd0;cmd[16]=0x1b;cmd[20]=0x10; // Fixed SSU ACTIVE, no data, no PRDT.
}
