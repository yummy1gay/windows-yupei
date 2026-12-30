// SPDX-License-Identifier: BSD-2-Clause
// GPIO78 -> PDC127 -> GIC SPI367/GSI399, pinned by source and the captured DT.
#pragma once
#define YU_PDC_BASE 0x0b220000U
#define YU_PDC_VERSION (YU_PDC_BASE+0x1000U)
#define YU_PDC_PIN 127U
#define YU_PDC_CFG (YU_PDC_BASE+0x110U+4U*YU_PDC_PIN)
#define YU_PDC_OLD_ENABLE (YU_PDC_BASE+0x10U+4U*(YU_PDC_PIN/32U))
#define YU_PDC_SPI 367U
#define YU_PDC_GSI (YU_PDC_SPI+32U)
#define YU_PDC_AUX_BASE 0x174000f0U
#define YU_PDC_AUX (YU_PDC_AUX_BASE+4U*(YU_PDC_SPI/32U))
#define YU_PDC_GPIO 0x0f14e000U
typedef struct { unsigned base,size; } YuPdcRegion;
static inline int YuPdcCanRead(unsigned address) {
    return address==YU_PDC_VERSION || address==YU_PDC_CFG || address==YU_PDC_OLD_ENABLE ||
        address==YU_PDC_AUX || address==YU_PDC_GPIO || address==YU_PDC_GPIO+4 ||
        address==YU_PDC_GPIO+8 || address==YU_PDC_GPIO+12;
}
