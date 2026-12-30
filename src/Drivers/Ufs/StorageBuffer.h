// SPDX-License-Identifier: MIT
// Resolve a split SRB into its original MDL without discarding its byte offset.
#pragma once
#include <stdint.h>
static inline int YuStorageBufferOffset(uintptr_t view,uintptr_t original,uintptr_t mapped,
        uint32_t span,uint32_t bytes,uint32_t *offset) {
    if(!offset || !bytes || bytes>span) return 0;
    if(view>=original && view-original<=span-bytes) {*offset=(uint32_t)(view-original);return 1;}
    if(view>=mapped && view-mapped<=span-bytes) {*offset=(uint32_t)(view-mapped);return 1;}
    return 0;
}
