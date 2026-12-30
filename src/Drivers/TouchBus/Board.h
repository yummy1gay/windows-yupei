// SPDX-License-Identifier: MIT
// Xiaomi Pad 8, Qualcomm SM8735. See YupeiPkg/Boot/Dsdt.asl.
#pragma once
#define YU_PAGE 0x1000U
#define YU_PIN_PAGE(pin) (0x0f100000U+(pin)*YU_PAGE)
#define YU_LCD_PAGE YU_PIN_PAGE(27U)
#define YU_IRQ_PAGE YU_PIN_PAGE(78U)
#define YU_SPI_PINS YU_PIN_PAGE(16U)
#define YU_GPIO_GSI 240U
#define YU_SPI_PAGE 0x00a90000U
#define YU_SPI_SIZE 0x4000U
#define YU_SPI_HZ 19200000U
#define YU_SPI_GSI 389U
#define YU_GCC_ROOT 0x00100000U
#define YU_GCC_SE4 (YU_GCC_ROOT+0x18000U)
#define YU_GCC_AHB (YU_GCC_ROOT+0x23000U)
#define YU_GCC_VOTE (YU_GCC_ROOT+0x52000U)
#define YU_GCC_VOTE_OFF 0x08U
#define YU_GCC_CBCR 0x3ccU
#define YU_GCC_CMD 0x3dcU
#define YU_GCC_CBCR_S 4U
#define YU_GCC_CBCR_M 0U
#define YU_M_AHB (1U<<20)
#define YU_S_AHB (1U<<21)
#define YU_SE4 (1U<<26)
#define YU_CTL 0x00U
#define YU_IO_REG 0x04U
#define YU_CFG 0x08U
#define YU_STATUS 0x0cU
#define YU_MUX (15U<<2)
#define YU_OUTPUT (1U<<9)
#define YU_EGPIO_PRESENT (1U<<11)
#define YU_EGPIO_OWNER (1U<<12)
#define YU_ROUTE (7U<<8)
#define YU_APPS (3U<<8)
#define YU_RISING ((1U<<2)|(1U<<1))
#define YU_RAW (1U<<4)
#define YU_EN (1U<<0)
#define YU_CFG_MASK (YU_ROUTE|0x1fU)
#define YU_LOGICAL_LCD 0U
#define YU_LOGICAL_IRQ 1U
#define YU_MASK_IRQ (1ULL<<YU_LOGICAL_IRQ)

static inline int YuLocalPin(unsigned ctl) {
    return ctl!=~0U && (!(ctl&YU_EGPIO_PRESENT) || (ctl&YU_EGPIO_OWNER));
}
static inline int YuCanReadPin(unsigned ctl) {
    return YuLocalPin(ctl) && !(ctl&(YU_MUX|YU_OUTPUT));
}
static inline int YuCanClaimInterrupt(unsigned ctl,unsigned cfg) {
    return YuCanReadPin(ctl) && !(cfg&YU_EN) &&
        ((cfg&YU_ROUTE)==0 || (cfg&YU_ROUTE)==YU_APPS);
}
static inline unsigned YuRising(unsigned original) {
    // Keep wake and reserved fields. Acknowledge a previous edge before unmasking.
    return (original&~YU_CFG_MASK)|YU_APPS|YU_RAW|YU_RISING;
}
static inline unsigned YuRestoreCfg(unsigned now,unsigned original) {
    return (now&~YU_CFG_MASK)|(original&YU_CFG_MASK);
}
static inline int YuCanMuxSpi(unsigned ctl) {
    return YuLocalPin(ctl) && !(ctl&YU_OUTPUT) && ((ctl&YU_MUX)==0 || (ctl&YU_MUX)==4);
}
static inline unsigned YuSpiMux(unsigned ctl) {
    // Function 1 on all four pins, 6 mA, bias disabled.
    return (ctl&~0x1ffU)|(2U<<6)|(1U<<2);
}
