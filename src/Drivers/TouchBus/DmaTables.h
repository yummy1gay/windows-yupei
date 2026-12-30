// SPDX-License-Identifier: BSD-2-Clause
// Fixed SMMUv2 stage-1 apertures. Construction does not program hardware.
#pragma once
typedef unsigned long long YuDmaWord;
#define YU_GPI_TABLE_PHYS 0x8a0100000ULL
#define YU_DMA_IOVA       0x40000000ULL
#define YU_DMA_PA_MASK    0xffffff000ULL
// XN/PXN, nG, AF, outer shareable, unprivileged RW, AttrIdx0 (normal NC), page.
#define YU_DMA_LEAF       ((3ULL<<53)|0xe43ULL)
#define YU_DMA_TCR        0x0080351cU
#define YU_DMA_TCR2       0x00038011U
#define YU_DMA_MAIR0      0x00000044U
