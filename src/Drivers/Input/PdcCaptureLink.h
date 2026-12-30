// SPDX-License-Identifier: BSD-2-Clause
// Kernel-only callable IRQ snapshot link; no GPIO mappings or SPI operations.
#pragma once
#define YU_PDC_CAPTURE_LINK_IOCTL 0x0022e0d8U
#define YU_PDC_CAPTURE_LINK_MAGIC 0x4b4c5059U
typedef struct {unsigned baseline,count,irq_tick,gpio_word;} YuPdcCaptureStamp;
typedef struct {
    unsigned size,version,nonce[2];
    void *context;
    unsigned (*wait)(void *,YuPdcCaptureStamp *);
    void (*release)(void *);
} YuPdcCaptureLink;
_Static_assert(sizeof(YuPdcCaptureLink)==40,"ARM64 kernel capture-link ABI");
