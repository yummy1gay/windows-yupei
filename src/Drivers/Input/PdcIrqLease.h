// SPDX-License-Identifier: BSD-2-Clause
// PDC3.8 pin127 transaction for a PnP owner of GSI399 and the two MMIO words.
// Only GPIO78 wakeup bit7 is owned; target7/detection remain intact.
// Parent GIC connection/synchronization belongs to Windows.
#pragma once
#include "PdcRegisters.h"
#define YU_PDC_IRQ_ENABLE 8U
#define YU_PDC_IRQ_TYPE 7U
#define YU_PDC_IRQ_RISING 6U
#define YU_PDC_IRQ_AUX_BIT (1U<<(YU_PDC_SPI%32U))
#define YU_PDC_GPIO_WAKE_ENABLE (1U<<7)
enum {YuPdcIrqIdle,YuPdcIrqConfiguring,YuPdcIrqPrepared,YuPdcIrqArmed,
      YuPdcIrqQuiescing,YuPdcIrqRetired,YuPdcIrqRetained};
typedef struct {
    void *context;
    int (*read)(void *,unsigned,unsigned *);
    int (*write)(void *,unsigned,unsigned);
    int (*interrupt_ready)(void *);
    // PASSIVE_LEVEL: allow Windows to service setup/type-change interrupts
    // while the PDC source is disabled. This is not a raw GIC pending clear.
    int (*settle)(void *);
    // Synchronize and inhibit ISR MMIO access in a D0 lifecycle callback after
    // restoring the disabled source. WDF then disconnects before map release.
    int (*synchronize)(void *);
    void (*barrier)(void *);
} YuPdcIrqIo;
typedef struct {
    volatile unsigned phase;
    unsigned version,originalCfg,originalAux,gpioControl,gpioIrq;
    unsigned reads,writes,prepared,enabled,restored,interruptSynchronized,error;
    unsigned gpioWakeEnabled,gpioWakeRestored;
} YuPdcIrqLease;
static inline void YuPdcIrqPhase(const YuPdcIrqIo *io,YuPdcIrqLease *s,unsigned phase) {
    s->phase=phase;io->barrier(io->context);
}
static inline int YuPdcIrqRead(const YuPdcIrqIo *io,YuPdcIrqLease *s,unsigned address,unsigned *value) {
    s->reads++;
    return !YuPdcCanRead(address) || io->read(io->context,address,value);
}
static inline int YuPdcIrqWrite(const YuPdcIrqIo *io,YuPdcIrqLease *s,unsigned address,unsigned value) {
    unsigned actual=0;
    if (address!=YU_PDC_CFG && address!=YU_PDC_AUX && address!=YU_PDC_GPIO+8) return 1;
    s->writes++;
    if (io->write(io->context,address,value)) return 1;
    io->barrier(io->context);
    return YuPdcIrqRead(io,s,address,&actual) || actual!=value;
}
static inline int YuPdcIrqPins(const YuPdcIrqIo *io,YuPdcIrqLease *s,int requireLow) {
    unsigned ctl=0,cfg=0,input=0;
    return YuPdcIrqRead(io,s,YU_PDC_GPIO,&ctl) ||
        YuPdcIrqRead(io,s,YU_PDC_GPIO+8,&cfg) ||
        (requireLow && YuPdcIrqRead(io,s,YU_PDC_GPIO+4,&input)) ||
        ctl!=s->gpioControl || cfg!=(s->gpioIrq|((s->gpioWakeEnabled && !s->gpioWakeRestored)?YU_PDC_GPIO_WAKE_ENABLE:0)) ||
        (requireLow && (input&1));
}
static inline int YuPdcIrqFail(const YuPdcIrqIo *io,YuPdcIrqLease *s,unsigned error) {
    s->error|=error;
    if (s->phase!=YuPdcIrqIdle) YuPdcIrqPhase(io,s,YuPdcIrqRetained);
    return 1;
}
static inline int YuPdcIrqPrepare(const YuPdcIrqIo *io,YuPdcIrqLease *s) {
    unsigned version=0,cfg=0,aux=0;
    if (!io || !s || !io->read || !io->write || !io->interrupt_ready ||
        !io->settle || !io->synchronize || !io->barrier || s->phase!=YuPdcIrqIdle) return 1;
    if (!io->interrupt_ready(io->context) ||
        YuPdcIrqRead(io,s,YU_PDC_VERSION,&s->version) ||
        YuPdcIrqRead(io,s,YU_PDC_CFG,&s->originalCfg) ||
        YuPdcIrqRead(io,s,YU_PDC_AUX,&s->originalAux) ||
        YuPdcIrqRead(io,s,YU_PDC_GPIO,&s->gpioControl) ||
        YuPdcIrqRead(io,s,YU_PDC_GPIO+8,&s->gpioIrq)) return YuPdcIrqFail(io,s,1);
    // Admit the measured native baseline, not a generic GPIO target7 claim.
    if (s->version!=0x30800 || s->originalCfg!=4 ||
        !(s->originalAux&YU_PDC_IRQ_AUX_BIT) || s->gpioControl!=1 || s->gpioIrq!=0x742 ||
        YuPdcIrqPins(io,s,1) || YuPdcIrqRead(io,s,YU_PDC_VERSION,&version) || version!=s->version ||
        YuPdcIrqRead(io,s,YU_PDC_CFG,&cfg) || cfg!=s->originalCfg) return YuPdcIrqFail(io,s,1);
    YuPdcIrqPhase(io,s,YuPdcIrqConfiguring);
    if (YuPdcIrqWrite(io,s,YU_PDC_CFG,YU_PDC_IRQ_RISING) ||
        YuPdcIrqRead(io,s,YU_PDC_AUX,&aux) ||
        (aux&YU_PDC_IRQ_AUX_BIT)!=(s->originalAux&YU_PDC_IRQ_AUX_BIT) ||
        YuPdcIrqWrite(io,s,YU_PDC_AUX,aux&~YU_PDC_IRQ_AUX_BIT)) return YuPdcIrqFail(io,s,2);
    // pinctrl-tuna.c: wakeup-present bit6, enable bit7. msm_gpio_wakeirq
    // enables this gate for mapped PDC pins. The measured742 has it disabled.
    if (YuPdcIrqWrite(io,s,YU_PDC_GPIO+8,s->gpioIrq|YU_PDC_GPIO_WAKE_ENABLE)) return YuPdcIrqFail(io,s,128);
    s->gpioWakeEnabled=1;
    if (io->settle(io->context) || !io->interrupt_ready(io->context) ||
        YuPdcIrqPins(io,s,1)) return YuPdcIrqFail(io,s,4);
    s->prepared=1;YuPdcIrqPhase(io,s,YuPdcIrqPrepared);return 0;
}
static inline int YuPdcIrqArm(const YuPdcIrqIo *io,YuPdcIrqLease *s) {
    unsigned cfg=0,aux=0;
    if (s->phase!=YuPdcIrqPrepared || !io->interrupt_ready(io->context) ||
        YuPdcIrqPins(io,s,1) || YuPdcIrqRead(io,s,YU_PDC_CFG,&cfg) || cfg!=YU_PDC_IRQ_RISING ||
        YuPdcIrqRead(io,s,YU_PDC_AUX,&aux) || (aux&YU_PDC_IRQ_AUX_BIT)) return YuPdcIrqFail(io,s,8);
    YuPdcIrqPhase(io,s,YuPdcIrqArmed);
    if (YuPdcIrqWrite(io,s,YU_PDC_CFG,YU_PDC_IRQ_RISING|YU_PDC_IRQ_ENABLE)) return YuPdcIrqFail(io,s,8);
    s->enabled=1;return 0;
}
static inline int YuPdcIrqFinish(const YuPdcIrqIo *io,YuPdcIrqLease *s) {
    unsigned cfg=0,aux=0,version=0,gpio=0;
    if (s->phase==YuPdcIrqIdle || s->phase==YuPdcIrqRetired) return s->error?1:0;
    YuPdcIrqPhase(io,s,YuPdcIrqQuiescing);
    if (YuPdcIrqRead(io,s,YU_PDC_CFG,&cfg) ||
        (cfg!=s->originalCfg && cfg!=YU_PDC_IRQ_RISING && cfg!=(YU_PDC_IRQ_RISING|YU_PDC_IRQ_ENABLE)))
        return YuPdcIrqFail(io,s,16);
    if ((cfg&YU_PDC_IRQ_ENABLE) && YuPdcIrqWrite(io,s,YU_PDC_CFG,cfg&~YU_PDC_IRQ_ENABLE))
        return YuPdcIrqFail(io,s,16);
    if (YuPdcIrqRead(io,s,YU_PDC_GPIO+8,&gpio) || ((gpio^s->gpioIrq)&~YU_PDC_GPIO_WAKE_ENABLE) ||
        YuPdcIrqWrite(io,s,YU_PDC_GPIO+8,(gpio&~YU_PDC_GPIO_WAKE_ENABLE)|(s->gpioIrq&YU_PDC_GPIO_WAKE_ENABLE)))
        return YuPdcIrqFail(io,s,128);
    s->gpioWakeRestored=1;
    // Restore only the captured owned AUX bit; never replay unowned bits.
    if (YuPdcIrqRead(io,s,YU_PDC_AUX,&aux) ||
        YuPdcIrqWrite(io,s,YU_PDC_AUX,(aux&~YU_PDC_IRQ_AUX_BIT)|(s->originalAux&YU_PDC_IRQ_AUX_BIT)) ||
        YuPdcIrqWrite(io,s,YU_PDC_CFG,s->originalCfg) || YuPdcIrqPins(io,s,0) ||
        YuPdcIrqRead(io,s,YU_PDC_VERSION,&version) || version!=s->version) return YuPdcIrqFail(io,s,64);
    // Restoring type can itself raise the vendor-described phantom. Keep the
    // OS handler connected while it retires setup events, then disable/drain.
    if (io->settle(io->context) || io->synchronize(io->context)) return YuPdcIrqFail(io,s,32);
    s->interruptSynchronized=1;
    s->restored=1;YuPdcIrqPhase(io,s,YuPdcIrqRetired);return s->error?1:0;
}
