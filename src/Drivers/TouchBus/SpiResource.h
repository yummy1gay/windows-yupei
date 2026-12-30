// SPDX-License-Identifier: MIT
#pragma once
#include "Board.h"

// QUP1 SE4, 8-bit, single CS, full-duplex and transmit-only.
enum YuRegister {
    Y_OUTPUT=0x24, Y_BUSY=0x40, Y_DIV=0x48, Y_DISABLE=0x64, Y_PROTOCOL=0x68,
    Y_CLK=0x7c, Y_CPHA=0x224, Y_LOOP=0x22c, Y_CPOL=0x230, Y_INVERT=0x24c,
    Y_CS=0x250, Y_GRAN=0x254, Y_DMA=0x258, Y_TOGGLE=0x25c, Y_TX0=0x260,
    Y_TX1=0x264, Y_BITS=0x268, Y_TX_LEN=0x26c, Y_RX_LEN=0x270, Y_DELAY=0x278,
    Y_RX0=0x284, Y_RX1=0x288, Y_SLAVE=0x2bc, Y_CMD=0x600, Y_END=0x604,
    Y_EVENTS=0x610, Y_LOCAL=0x614, Y_CLEAR=0x618, Y_TX=0x700, Y_RX=0x780,
    Y_TX_COUNT=0x800, Y_RX_COUNT=0x804, Y_GSI=0xe18, Y_IRQ=0xe1c,
    Y_TX_HW=0xe24, Y_RX_HW=0xe28
};
#define YU_MAX_BYTES 8192U
#define YU_BUSY_MASK 0x1001U
int YuSpiResource(const unsigned char *p,unsigned n);
