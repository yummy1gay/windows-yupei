// SPDX-License-Identifier: BSD-2-Clause
// Configure and restore the owned GPII0 rings. NO START or low doorbell writes.
#pragma once
#include "GpiControl.h"
#include "BootLayout.h"
#define YU_RING_FIELDS 30U
typedef struct {
    unsigned status,phase,safe,reads,writes,traps,fault;
    unsigned captured,attempted,configured,restored;
    unsigned mismatch,expected,actual,called;
    unsigned before[YU_RING_FIELDS];
} YuRingResult;
// Derived register fields from the pinned msm_gpi register descriptions.
// TX/RX rings: 64 x 16 bytes. Event ring: 128 x 16 bytes (DT ev-factor=1), within one owned page.
// Each address lies inside the four-page private SMMU aperture.
static const unsigned yu_ring_addr[YU_RING_FIELDS]={
    0xa10000,0xa10004,0xa10008,0xa1000c,0xa12004,0xa1005c,
    0xa10060,0xa10064,0xa10068,0xa1006c,
    0xa10080,0xa10084,0xa10088,0xa1008c,0xa1200c,0xa100dc,
    0xa100e0,0xa100e4,0xa100e8,0xa100ec,
    0xa11000,0xa11004,0xa11008,0xa1100c,0xa12104,0xa11020,
    0xa11028,0xa1102c,0xa11030,0xa11034
};
static const unsigned yu_ring_val[YU_RING_FIELDS]={
    0x1000000a,1024,0x40000000,0,0,1,0x10014,0,0,0,
    0x10000002,1024,YU_SPI_RX_BASE,0,0,1,0x14,0,0,0,
    0x10010002,2048,YU_SPI_EV_BASE,0,0,0,0,0,0,0
};
static unsigned YuRingMask(unsigned i) {
    return i==0 || i==10 ? 0xff07c00fU:i==20 ? 0xff01000fU:~0U;
}
static int YuRingRead(const YuControlIo *io,YuRingResult *r,unsigned a,unsigned *v) {
    r->reads++;
    if (!io->read(a,v)) return 1;
    r->status|=2;r->traps++;if (!r->fault) r->fault=a;return 0;
}
static int YuRingSet(const YuControlIo *io,YuRingResult *r,unsigned i,unsigned value) {
    unsigned actual=0;r->writes++;
    if (io->write(yu_ring_addr[i],value)) {
        r->status|=2;r->traps++;if (!r->fault) r->fault=yu_ring_addr[i];return 0;
    }
    if (!YuRingRead(io,r,yu_ring_addr[i],&actual)) return 0;
    if ((actual&YuRingMask(i))==(value&YuRingMask(i))) return 1;
    r->status|=4;
    if (!r->mismatch) {r->mismatch=yu_ring_addr[i];r->expected=value;r->actual=actual;}
    return 0;
}
static int YuRingCapture(const YuControlIo *io,YuRingResult *r) {
    for (unsigned i=0;i<sizeof(*r);i++) ((unsigned char *)r)[i]=0;
    r->safe=1;r->phase=1;
    for (unsigned i=0;i<YU_RING_FIELDS;i++) {
        if (!YuRingRead(io,r,yu_ring_addr[i],&r->before[i])) return 0;
        r->captured++;
    }
    // Both channels and the event resource must still be free.
    if (r->before[0] || r->before[10] || r->before[20]) {r->status|=1;return 0;}
    return 1;
}
static unsigned YuRingConfigure(const YuControlIo *io,void *context) {
    YuRingResult *r=context;r->called=1;r->phase=2;
    if (r->captured!=YU_RING_FIELDS || r->status) {r->status|=1;return 1;}
    // A previous ALLOC must have succeeded for all three resources.
    for (unsigned c=0;c<3;c++) {
        unsigned value=0;
        if (!YuRingRead(io,r,yu_ring_addr[10*c],&value)) return 1;
        if (((value>>20)&15)!=1) {r->status|=1;return 1;}
    }
    for (unsigned i=0;i<YU_RING_FIELDS;i++) {
        r->attempted=i+1;r->safe=0;
        if (!YuRingSet(io,r,i,yu_ring_val[i])) return 1;
        r->configured++;
    }
    r->phase=3;return 0;
}
static void YuRingRestore(const YuControlIo *io,YuRingResult *r,unsigned resources_free) {
    if (!r->attempted) return;
    r->phase=4;
    // Do not rewrite any ring while ownership or command completion is unclear.
    if (!resources_free) {r->status|=8;r->safe=0;return;}
    for (unsigned c=0;c<3;c++) {
        unsigned value=0;
        if (!YuRingRead(io,r,yu_ring_addr[10*c],&value) || ((value>>20)&15)) {
            r->status|=8;r->safe=0;return;
        }
    }
    unsigned failed=0;
    for (unsigned n=r->attempted;n;n--) {
        unsigned i=n-1;
        if (!YuRingSet(io,r,i,r->before[i]&YuRingMask(i))) failed=1;
        else r->restored++;
    }
    r->safe=!failed;
    if (failed) r->status|=16;
    r->phase=5;
}
