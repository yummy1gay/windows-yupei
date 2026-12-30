// SPDX-License-Identifier: MIT
// Fixed NOP OUT only. No CDB, query, payload or caller-selected operation.
#pragma once
// ABL can hand over RUN=1; EFI hands over RUN=0. Only list setup (phase 7)
// may start a previously stopped UTRL. Other writes are stop/saved restoration.
static inline int YuUfsRunAllowed(unsigned saved_run,unsigned phase,unsigned value) {
    return saved_run<=1 && value<=1 && (value==0 || value==saved_run || (value==1 && phase==7));
}
#include <stdint.h>
#define YU_UFS_NOP_TAG 0U // Task tag equals UTRD slot, as in vendor ufshcd.c.
#define YU_UFS_RESPONSE_OFFSET 0x1200U
#define YU_UFS_LIST_IOVA 0x40000000U
#define YU_UFS_UCD_IOVA  0x40001000U
static inline void YuUfsNopBuild(volatile uint8_t *data) {
    for(unsigned i=0;i<0x4000;i++) data[i]=0;
    volatile uint32_t *trd=(volatile uint32_t *)data;
    trd[0]=0x11000000U; // CT=UFS storage, interrupt requested, no data direction.
    trd[2]=15;trd[4]=YU_UFS_UCD_IOVA;trd[5]=0;
    trd[6]=(128U<<16)|128U; // Vendor UCD: 512-byte command and response; DWORD units.
    trd[7]=(256U<<16); // PRDT at UCD+1024, zero entries, no data payload.
    data[0x1000]=0;data[0x1003]=YU_UFS_NOP_TAG;
    for(unsigned i=0;i<512;i++) data[YU_UFS_RESPONSE_OFFSET+i]=0xcc;
}
static inline int YuUfsNopResponse(const volatile uint8_t *data) {
    const volatile uint32_t *trd=(const volatile uint32_t *)data;
    return (trd[2]&255)==0 && data[YU_UFS_RESPONSE_OFFSET]==0x20 &&
        data[YU_UFS_RESPONSE_OFFSET+3]==YU_UFS_NOP_TAG && data[YU_UFS_RESPONSE_OFFSET+6]==0 &&
        data[YU_UFS_RESPONSE_OFFSET+10]==0 && data[YU_UFS_RESPONSE_OFFSET+11]==0;
}
