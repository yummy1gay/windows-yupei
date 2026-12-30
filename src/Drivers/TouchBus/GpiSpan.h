// SPDX-License-Identifier: BSD-2-Clause
// A synchronous kernel buffer, never a caller-supplied physical DMA address.
#pragma once
#define YU_GPI_MAX_WIRE 5632U
typedef struct { const unsigned char *data; unsigned bytes; } YuGpiTxSpan;
static inline unsigned YuGpiSpanWord(const YuGpiTxSpan *span,unsigned start) {
    unsigned value=0;
    if (!span || !span->data || span->bytes<2 || span->bytes>YU_GPI_MAX_WIRE || (start&3)) return 0;
    for (unsigned i=0;i<4 && start+i<span->bytes;i++) value|=(unsigned)span->data[start+i]<<(8*i);
    return value;
}
