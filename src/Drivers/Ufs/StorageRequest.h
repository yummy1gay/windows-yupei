// SPDX-License-Identifier: MIT
// Storage-stack CDB firewall. Never forward an untrusted CDB to the UFS device.
#pragma once
#include <stdint.h>
#include "ScsiReadPacket.h"

// Single physically contiguous PRD in our private IOVA aperture.
#ifdef YU_STORAGE_WIN11_UFS
#define YU_STORAGE_MAX_TRANSFER (128u*1024u)
#else
#define YU_STORAGE_MAX_TRANSFER 4096u
#endif
#define YU_STORAGE_BREAKS (YU_STORAGE_MAX_TRANSFER/4096u+1u)
typedef struct {
    unsigned enabled, target_lun;
    uint64_t capacity, first_lba, last_lba;
} YuStorageWindow;
// This profile assumes the reference Windows partition on LUN0. There is
// no runtime override. Confirm the actual partition boundaries before use.
#ifdef YU_STORAGE_WIN11_UFS
static const YuStorageWindow YuStorageWriteWindow={1,0,30830592,14988288,30830335};
#else
static const YuStorageWindow YuStorageWriteWindow={0,0,0,0,0};
#endif
static inline unsigned YuStorageWindowValid(const YuStorageWindow *w,unsigned lun,uint64_t capacity) {
    // Reserve 34 primary and 33 backup blocks, conservatively even on 4Kn.
    return w && w->enabled==1 && lun<6 && w->target_lun==lun &&
        capacity>67 && w->capacity==capacity && w->first_lba>=34 &&
        w->first_lba<=w->last_lba && w->last_lba<capacity-33;
}
static inline unsigned YuStorageWindowContains(const YuStorageWindow *w,unsigned lun,
        uint64_t capacity,uint64_t lba,uint32_t blocks) {
    return YuStorageWindowValid(w,lun,capacity) && blocks &&
        lba>=w->first_lba && lba<=w->last_lba && (uint64_t)blocks-1<=w->last_lba-lba;
}
enum YuStorageAction {YuStorageReject, YuStorageLocal, YuStorageRead, YuStorageWrite, YuStorageSync};
typedef struct {
    enum YuStorageAction action;
    uint64_t lba;
    uint32_t blocks, bytes;
} YuStorageRequest;

static inline uint64_t YuStorageBe64(const uint8_t *p) {
    return (uint64_t)YuGetBe32(p)<<32|YuGetBe32(p+4);
}

// Only implemented local commands, READ and guarded WRITE/SYNC are accepted.
// Bidirectional, vendor, security, UNMAP, format and unknown commands fail closed.
static inline YuStorageRequest YuStorageDecodeWithWindow(const uint8_t *cdb,unsigned length,
        unsigned lun,uint64_t capacity,unsigned buffer_bytes,unsigned data_in,unsigned data_out,
        const YuStorageWindow *window) {
    YuStorageRequest r={YuStorageReject,0,0,0};
    if(!cdb || !length || lun>=6 || !capacity || (data_in && data_out)) return r;
    if(data_out && cdb[0]!=0x2a && cdb[0]!=0x8a) return r;
    switch(cdb[0]) {
    case 0x03:
        if(length==6 && data_in && !cdb[1] && !cdb[2] && !cdb[3] && !cdb[5]) r.action=YuStorageLocal;
        break;
    case 0xa0:
        if(length==12 && data_in && !cdb[1] && !cdb[2] && !cdb[3] && !cdb[4] && !cdb[5] && !cdb[10] && !cdb[11]) r.action=YuStorageLocal;
        break;
    case 0x00: if(length==6 && !buffer_bytes && !cdb[1] && !cdb[2] && !cdb[3] && !cdb[4] && !cdb[5]) r.action=YuStorageLocal;break;
    case 0x12: // Local standard/VPD replies only; nothing forwarded to UFS.
        if(length==6 && data_in && !(cdb[1]&~1u) && !cdb[5] &&
           ((!(cdb[1]&1) && !cdb[2]) || ((cdb[1]&1) && (cdb[2]==0 || cdb[2]==0x80 || cdb[2]==0x83)))) r.action=YuStorageLocal;
        break;
    case 0x25:
        if(length==10 && data_in && !cdb[1] && !YuGetBe32(cdb+2) && !cdb[6] && !cdb[7] && !cdb[8] && !cdb[9]) r.action=YuStorageLocal;
        break;
    case 0x9e:
        if(length==16 && data_in && cdb[1]==0x10 && !YuStorageBe64(cdb+2) && !cdb[14] && !cdb[15]) r.action=YuStorageLocal;
        break;
    case 0x1a: // MODE SENSE(6), WP header only, no unimplemented pages.
        if(length==6 && data_in && !(cdb[1]&~8u) && (cdb[2]==0 || cdb[2]==8 || cdb[2]==0x1c || cdb[2]==0x3f) && !cdb[3] && !cdb[5]) r.action=YuStorageLocal;
        break;
    case 0x5a:
        if(length==10 && data_in && !(cdb[1]&~8u) && (cdb[2]==0 || cdb[2]==8 || cdb[2]==0x1c || cdb[2]==0x3f) && !cdb[3] && !cdb[4] && !cdb[5] && !cdb[6] && !cdb[9]) r.action=YuStorageLocal;
        break;
    case 0x28:
    case 0x2a:
        if(length!=10 || (cdb[1]&~0x18u) || cdb[6] || cdb[9]) break;
        r.lba=YuGetBe32(cdb+2);r.blocks=(uint32_t)cdb[7]<<8|cdb[8];
        r.action=cdb[0]==0x28?YuStorageRead:YuStorageWrite;break;
    case 0x88:
    case 0x8a:
        if(length!=16 || (cdb[1]&~0x18u) || cdb[14] || cdb[15]) break;
        r.lba=YuStorageBe64(cdb+2);r.blocks=YuGetBe32(cdb+10);
        r.action=cdb[0]==0x88?YuStorageRead:YuStorageWrite;break;
    case 0x35:
        if(length!=10 || cdb[1] || cdb[6] || cdb[9]) break;
        r.lba=YuGetBe32(cdb+2);r.blocks=(uint32_t)cdb[7]<<8|cdb[8];r.action=YuStorageSync;break;
    case 0x91:
        if(length!=16 || cdb[1] || cdb[14] || cdb[15]) break;
        r.lba=YuStorageBe64(cdb+2);r.blocks=YuGetBe32(cdb+10);r.action=YuStorageSync;break;
    }
    if(r.action==YuStorageRead || r.action==YuStorageWrite) {
        if(r.blocks>YU_STORAGE_MAX_TRANSFER/4096u ||
           (r.action==YuStorageRead?(!data_in || data_out):(!data_out || data_in)) ||
           r.lba>=capacity || r.blocks>capacity-r.lba ||
           buffer_bytes!=r.blocks*4096u) r.action=YuStorageReject;
        else r.bytes=r.blocks*4096u;
    }
    if(r.action==YuStorageWrite && !YuStorageWindowContains(window,lun,capacity,r.lba,r.blocks))
        r.action=YuStorageReject;
    if(r.action==YuStorageSync) {
        // Windows also sends a whole-device flush (LBA=0, count=0). Project
        // that no-data barrier onto the sole writable partition; never send
        // the original global CDB. Other zero lengths mean through LUN end.
        if(!r.lba && !r.blocks && YuStorageWindowValid(window,lun,capacity) &&
           window->last_lba-window->first_lba<UINT32_MAX) {
            r.lba=window->first_lba;r.blocks=(uint32_t)(window->last_lba-window->first_lba+1);
        } else if(!r.blocks && r.lba<capacity && capacity-r.lba<=UINT32_MAX)
            r.blocks=(uint32_t)(capacity-r.lba);
        if(buffer_bytes || data_in || data_out ||
           !YuStorageWindowContains(window,lun,capacity,r.lba,r.blocks)) r.action=YuStorageReject;
    }
    return r;
}

static inline YuStorageRequest YuStorageDecode(const uint8_t *cdb,unsigned length,
        unsigned lun,uint64_t capacity,unsigned bytes,unsigned in,unsigned out) {
    return YuStorageDecodeWithWindow(cdb,length,lun,capacity,bytes,in,out,&YuStorageWriteWindow);
}
// Port-level flush has no caller range. Flush only the configured partition.
// Read-only flush/shutdown is completed locally by the front end.
static inline YuStorageRequest YuStorageFlushRequest(const YuStorageWindow *w,unsigned lun,uint64_t capacity) {
    YuStorageRequest r={YuStorageReject,0,0,0};
    if(YuStorageWindowValid(w,lun,capacity) && w->last_lba-w->first_lba<UINT32_MAX) {
        r.action=YuStorageSync;r.lba=w->first_lba;r.blocks=(uint32_t)(w->last_lba-w->first_lba+1);
    }
    return r;
}

// Only already-decoded requests, rechecked against the same immutable window.
// No raw CDB forwarding. Failed builds leave DMA byte-for-byte unchanged.
static inline unsigned YuStoragePacketBuild(volatile uint8_t *dma,unsigned lun,uint64_t capacity,
        const YuStorageWindow *w,YuStorageRequest r,unsigned opcode,unsigned fua) {
    if(!dma || lun>=6 || !capacity) return 0;
    if(r.action==YuStorageRead || r.action==YuStorageWrite) {
        if(!r.blocks || r.blocks>YU_STORAGE_MAX_TRANSFER/4096u ||
           r.bytes!=4096u*r.blocks || r.lba>=capacity || r.blocks>capacity-r.lba) return 0;
        if(r.action==YuStorageRead) {
            if(opcode!=0x28 && opcode!=0x88) return 0;
            opcode=0x88;
        } else if((opcode!=0x2a && opcode!=0x8a) ||
                  !YuStorageWindowContains(w,lun,capacity,r.lba,r.blocks) ||
                  (opcode==0x2a && r.lba>UINT32_MAX)) return 0;
    } else if(r.action==YuStorageSync) {
        if((opcode!=0x35 && opcode!=0x91) || r.bytes ||
           !YuStorageWindowContains(w,lun,capacity,r.lba,r.blocks) ||
           (opcode==0x35 && (r.lba>UINT32_MAX || r.blocks>65535))) return 0;
    } else return 0;
#ifdef YU_STORAGE_WIN11_UFS
    // Reinitialize slot 0, command, response and PRD. Do not byte-zero the
    // uncached payload: WRITE fills it and READ requires zero residual.
    volatile uint32_t *words=(volatile uint32_t *)dma;
    for(unsigned i=0;i<8;i++) words[i]=0;
    for(unsigned i=0x1000/4;i<0x1410/4;i++) words[i]=0;
    words[0]=0x11000000;words[2]=15;words[4]=YU_UFS_UCD_IOVA;
    words[6]=(128u<<16)|128u;words[7]=256u<<16;
#else
    YuUfsNopBuild(dma);
#endif
    volatile uint32_t *trd=(volatile uint32_t *)dma;
    volatile uint8_t *cmd=dma+0x1000;
    cmd[0]=1;cmd[2]=(uint8_t)lun;
    if(r.bytes) {
        unsigned read=r.action==YuStorageRead;
        trd[0]=read?0x15000000u:0x13000000u;trd[7]|=1;
        volatile uint32_t *prd=(volatile uint32_t *)(dma+0x1400);
        prd[0]=YU_UFS_DATA_IOVA;prd[3]=r.bytes-1;
        cmd[1]=read?0x40:0x20;YuPutBe32(cmd+12,r.bytes);
    }
    volatile uint8_t *wire=dma+0x1010;
    for(unsigned i=0;i<16;i++) wire[i]=0;
    wire[0]=(uint8_t)opcode;
    if(r.action==YuStorageWrite) wire[1]=(uint8_t)(fua?8:0);
    if(opcode==0x2a || opcode==0x35) {
        YuPutBe32(wire+2,(uint32_t)r.lba);wire[7]=(uint8_t)(r.blocks>>8);wire[8]=(uint8_t)r.blocks;
    } else {
        for(unsigned i=0;i<8;i++) wire[2+i]=(uint8_t)(r.lba>>(56-8*i));
        YuPutBe32(wire+10,r.blocks);
    }
    return 1;
}

static inline unsigned YuStorageReadBuild(volatile uint8_t *dma,unsigned lun,
        uint64_t capacity,const uint8_t *cdb,unsigned length,unsigned bytes) {
    YuStorageRequest r=YuStorageDecode(cdb,length,lun,capacity,bytes,1,0);
    return r.action==YuStorageRead &&
        YuStoragePacketBuild(dma,lun,capacity,&YuStorageWriteWindow,r,cdb[0],0)?r.bytes:0;
}
