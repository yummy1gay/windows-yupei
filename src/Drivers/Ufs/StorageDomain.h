// SPDX-License-Identifier: MIT
// Pure ordered SMMUv2 detach plan; callbacks implement bounded MMIO operations.
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t sctlr,active,tcr2,tcr,mair,cbar,cba2r,route,lo,hi;
    uint64_t ttbr;
} YuStorageDomainSaved;
typedef struct {
    void *context;
    int (*set)(void *,unsigned region,unsigned offset,uint32_t value);
    int (*ttbr)(void *,uint64_t value);
    int (*drain)(void *);
} YuStorageDomainOps;
// Requires proven UTRLSTOP, no outstanding transfer/task doorbells, exclusive
// SID60/CB82 ownership, and interrupts masked. Preflight requires an unused bank.
// Like the pinned vendor arm_smmu_write_context_bank(NULL), disable the bank
// rather than changing its CBAR type to reset's stage-2 encoding. Clear the
// private TTBR as well; do not retain a domain reference to port-owned RAM.
static inline int YuStorageDomainDetach(const YuStorageDomainOps *o,const YuStorageDomainSaved *s) {
    return o->set(o->context,2,0xc00,0x20000) && // isolate SID60 (FAULT)
        o->set(o->context,4,0,0) && // prohibit speculative table walks
        o->drain(o->context) && // TLBIASID82 + TLBSYNC, bounded completion
        o->ttbr(o->context,0) && o->drain(o->context) &&
        o->set(o->context,2,0xc00,s->route) &&
        o->set(o->context,1,0x50,s->lo) && o->set(o->context,1,0x54,s->hi);
}
