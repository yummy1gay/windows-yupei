// SPDX-License-Identifier: MIT
#pragma once
#include "StorageRequest.h"
// Tables + guard + transfer list + command descriptor precede the payload.
#ifdef YU_STORAGE_WIN11_UFS
#define YU_OWNED_DMA_BYTES (0x4000u+YU_UFS_DATA_OFFSET+YU_STORAGE_MAX_TRANSFER)
#endif
#include "../TouchBus/OwnedDma.h"

static inline int YuStorageMappings(const volatile YuDmaWord *m,YuDmaWord root,unsigned bytes) {
    if(!m || bytes>YU_STORAGE_MAX_TRANSFER || (bytes&4095)) return 0;
    if(m[1]!=YuOwnedDmaTableWord(root,1) || m[512]!=YuOwnedDmaTableWord(root,512)) return 0;
    for(unsigned i=1024;i<1024+(YU_UFS_DATA_OFFSET+bytes)/4096;i++)
        if(m[i]!=YuOwnedDmaTableWord(root,i)) return 0;
    return 1;
}
