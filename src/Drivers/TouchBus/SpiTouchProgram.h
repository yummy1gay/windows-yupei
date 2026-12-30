// SPDX-License-Identifier: BSD-2-Clause
// Fixed volatile NT36532 register probe, from the pinned p82 nt36xxx.c.
// No flash-programming command, firmware download or arbitrary host payload.
#pragma once
// Native bootloader controls measured before any writes. Accept only this
// exact quiescent GPIO baseline and retain OE unchanged
// when selecting the DT active mux/drive/bias, as the vendor pinctrl does.
static unsigned YuSpiTouchPinBase(unsigned pin) {return pin<2?0x1a00:1;}
static unsigned YuSpiTouchLength(unsigned transfer) {
    static const unsigned char lengths[]={3,2,3,7,8,3,3,8};
    return lengths[transfer];
}
static unsigned YuSpiTouchTx(unsigned transfer,unsigned word) {
    // Each entry occupies two little-endian words; unused bytes are zero.
    static const unsigned tx[][2]={
        {0x00683fff,0}, // Page 0x1fb400: ff, address>>15, address>>7.
        {0x000069be,0}, // SWRST_SIF 0x1fb43e: write 0x69; then wait 5 ms.
        {0x00623fff,0}, // Page 0x1fb100.
        {0x00000084,0}, // Vendor's seven-byte zero-write at trim offset 4.
        {0x00000004,0}, // Eight-byte ID read, including address/dummy.
        {0x00623fff,0}, // Same page, explicitly select for cascade register.
        {0x0000002c,0}, // Three-byte cascade read (one data byte).
        {0x00000004,0}, // Repeat the full ID read, same page.
    };
    return tx[transfer][word];
}
