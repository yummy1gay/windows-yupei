// SPDX-License-Identifier: BSD-2-Clause
// One external SPI DMA lease over the caller's owned memory and routes.
// Compose after SpiDma, TouchBootDma and TouchBootIrq; no OS or bank API.
#pragma once
#include "GpiWire.h"

static unsigned YuGpiWireExchange(const YuGpiWireIo *io,YuGpiWireResult *wire,
                                 YuNopResult *r,unsigned probe,unsigned length) {
    const YuControlIo *control=io->access->control;
    unsigned mask=r->spi_pin_mask,pins[4],cfg[4];
    for (unsigned i=0;i<4;i++) {pins[i]=r->spi_pins[i];cfg[i]=r->spi_pin_cfg[i];}
    unsigned rearm=wire->cycles && wire->remaining==0x80 && r->safe &&
        r->phase==6 && r->reset==3 && r->spi_completed && io->channels->safe && io->ring->safe;
    *r=(YuNopResult){0};
    r->safe=1;r->boot_probe=probe;r->boot_length=length;r->boot_rearm=rearm;r->spi_pin_mask=mask;
    for (unsigned i=0;i<4;i++) {r->spi_pins[i]=pins[i];r->spi_pin_cfg[i]=cfg[i];}
    if (!YuOwnedDmaVerify(io->memory,io->root,YU_OWNED_DMA_BYTES) ||
        !YuTouchActive()) {wire->status|=1;return 0;}
    if (!YuRingCapture(control,io->ring)) return 0;
    YuControlAcquire(control,io->channels);
    if (io->channels->status || io->channels->allocated!=7 || YuRingConfigure(control,io->ring)) goto retire;
    YuSpiDmaPrepare(io->access,r);
    if (r->status || r->phase!=3) goto retire;
    YuSpiDmaConfigure(io->access,r);
    if (r->status || !r->config_captured) goto retire;
    if (length==5450 && io->capture_ready && !io->capture_ready(io->capture_context)) {
        r->status|=8;r->timeouts++;goto retire;
    }
    YuTouchBootDma(io->access,r);
retire:
    if (r->attempted && r->phase!=6) YuSpiDmaStop(io->access,r);
    if (r->safe && !r->status && r->spi_completed) {
        unsigned details[12];
        YuTouchBootIrq(io->access,r,&wire->remaining,details);
    }
    if (r->safe) {
        if (!io->channels->safe && io->channels->phase!=6) YuControlRelease(control,io->channels);
        YuRingRestore(control,io->ring,io->channels->safe);
    }
    io->access->barrier();
    if (!YuTouchActive()) {wire->status|=1;return 0;}
    if (r->status || !r->safe || !r->spi_completed || !io->channels->safe || io->channels->status ||
        io->channels->allocated!=7 || io->channels->released!=7 || !io->ring->safe || io->ring->status ||
        io->ring->configured!=30 || io->ring->restored!=30 || r->started!=3 || r->reset!=3 ||
        !YuOwnedDmaVerify(io->memory,io->root,YU_OWNED_DMA_BYTES)) return 0;
    wire->cycles++;wire->wire_bytes+=length;
    return 1;
}
