// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include "GpiChannel.h"
#include "BootLayout.h"
#include "SpiResource.h"
#include "SpiTouchProgram.h"

#define YU_SPI_ECHO 0x7e96c35aU
#define YU_SPI_RX_SEED 0xffaa55ccU
#define YU_SPI_TX_END (0x40000020U+32U*YU_SPI_TRANSFERS)
#define YU_SPI_EVENT_END (YU_SPI_EV_BASE+16U+32U*YU_SPI_TRANSFERS)
#define YU_SPI_EVENT_MIN (YU_SPI_EV_BASE+16U)
#define YU_SPI_EVENT_WORD (YU_SPI_EV_RING_WORD+4U)
#define YU_SPI_DATA_TRE (YU_SPI_TX_END-16U)
#define YU_SPI_TX_WORDS (8U+8U*YU_SPI_TRANSFERS)
#define YU_SPI_RX_TRE 4U
static const unsigned yu_spi_config_offsets[]={Y_OUTPUT,Y_DIV,Y_CLK,Y_CPHA,Y_LOOP,Y_CPOL,
    Y_INVERT,Y_CS,Y_GRAN,Y_DMA,Y_TOGGLE,Y_TX0,Y_TX1,Y_BITS,Y_TX_LEN,Y_RX_LEN,Y_DELAY,
    Y_RX0,Y_RX1,Y_GSI,Y_IRQ};

static unsigned YuSpiRxWord(const YuNopResult *r) {
    (void)r;return YU_BOOT_RX_WORD;
}
static unsigned YuSpiLength(unsigned transfer) {
    return YuSpiTouchLength(transfer);
}
static unsigned YuSpiInitialWord(unsigned index) {
    static const unsigned config[]={
        0x03000004,
        0,1,0x00220001,0,0,0,0x00010100};
    if (index<8) return config[index];
    if (index<YU_SPI_TX_WORDS) {
        unsigned transfer=(index-8)/8,word=(index-8)%8;
        unsigned length=YuSpiLength(transfer);
        unsigned tre[]={3,0,length,0x00200801,0x40003000+4*YU_SPI_BUFFER_WORDS*transfer,0,length,0x00100200};
        return tre[word];
    }
    if (index>=1024 && index<1024+4*YU_SPI_TRANSFERS) {
        unsigned transfer=(index-1024)/4,word=(index-1024)%4;
        unsigned tre[]={0x40003040+4*YU_SPI_BUFFER_WORDS*transfer,0,YuSpiLength(transfer),0x00100000};
        return tre[word];
    }
    if (index>=3072 && index<3072+YU_SPI_BUFFER_WORDS*YU_SPI_TRANSFERS) {
        return YuSpiTouchTx((index-3072)/2,(index-3072)%2);
    }
    if (index>=3088 && index<3088+YU_SPI_BUFFER_WORDS*YU_SPI_TRANSFERS) return YU_SPI_RX_SEED;
    if (index<256 || (index>=1024 && index<1280) || (index>=2048 && index<2560)) return 0;
    return 0x39e8bc15U;
}

static int YuSpiDmaIdle(const YuNopIo *io,YuNopResult *r) {
    unsigned state=0,tx=0,rx=0;
    return YuNopRead(io,r,YU_SPI_PAGE+Y_BUSY,&state) && !(state&YU_BUSY_MASK) &&
        YuNopRead(io,r,YU_SPI_PAGE+Y_TX_COUNT,&tx) && !(tx&0xfffffff) &&
        YuNopRead(io,r,YU_SPI_PAGE+Y_RX_COUNT,&rx) && !(rx&0x1ffffff);
}

static unsigned YuSpiArenaWord(unsigned index,const YuNopResult *r) {
    if (index<8) return YuSpiInitialWord(index);
    if (index<16) {
        unsigned tre[]={3,0,r->boot_length,0x00200801,YU_BOOT_TX_DATA,0,r->boot_length,0x00100200};
        return tre[index-8];
    }
    if (index>=YU_SPI_RX_RING_WORD && index<YU_SPI_RX_RING_WORD+4) {
        unsigned tre[]={YU_BOOT_RX_DATA,0,r->boot_length,0x00100000};return tre[index-YU_SPI_RX_RING_WORD];
    }
    if (index>=YU_BOOT_TX_WORD && index<YU_BOOT_TX_WORD+YU_BOOT_DATA_WORDS) {
        unsigned start=4*(index-YU_BOOT_TX_WORD);
        if (r->boot_probe<8) return start<8?YuSpiTouchTx(r->boot_probe,start/4):0;
        return YU_SPI_BANK_TX_WORD(r,start);
    }
    if (index>=YU_BOOT_RX_WORD && index<YU_BOOT_RX_WORD+YU_BOOT_DATA_WORDS) return YU_SPI_RX_SEED;
    if (index<256 || (index>=YU_SPI_RX_RING_WORD && index<YU_SPI_RX_RING_WORD+256) ||
        (index>=YU_SPI_EV_RING_WORD && index<YU_SPI_EV_RING_WORD+512)) return 0;
    return 0x39e8bc15;
}

static void YuSpiDmaCheck(const YuNopIo *io,YuNopResult *r) {
    io->barrier();
    unsigned crc=~0U;
    for (unsigned index=0;index<4096;index++) {
        unsigned value=0,expected=YuSpiArenaWord(index,r);
        if (r->config_captured && index>=YU_SPI_EV_RING_WORD && index<YU_SPI_EV_RING_WORD+4) expected=r->config_event[index-YU_SPI_EV_RING_WORD];
        if (index>=YU_SPI_EV_RING_WORD+4 && index<YU_SPI_EV_RING_WORD+4+8*r->spi_completed) {
            unsigned word=index-YU_SPI_EV_RING_WORD-4;
            expected=r->spi_events[word/8][word%8];
        }
        r->memreads++;
        unsigned failed=io->load(index,&value);
        if (r->spi_completed && index>=YU_BOOT_RX_WORD && index<YU_BOOT_RX_WORD+(r->boot_length+3)/4) {
            unsigned bytes=r->boot_length-4*(index-YU_BOOT_RX_WORD);if (bytes>4) bytes=4;
            for (unsigned i=0;i<bytes;i++) crc=YuDataCrc(crc,(value>>(8*i))&255);
            unsigned mask=bytes==4?~0U:(1U<<(8*bytes))-1;
            expected=(value&mask)|(YU_SPI_RX_SEED&~mask);
        }
        if (failed || value!=expected) {
            r->memory_bad++;
            if (!r->first_bad) r->first_bad=0x40000000+4*index;
        }
    }
    if (r->spi_completed && ~crc!=r->boot_crc) r->memory_bad++;
    if (r->memory_bad) r->status|=32;
}

static unsigned YuSpiPinsClaim(const YuNopIo *io,YuNopResult *r) {
    unsigned value=0;
    // Validate all four pins before the first mux write. No interrupt changes.
    for (unsigned i=0;i<4;i++) {
        unsigned address=YU_SPI_PINS+YU_PAGE*i;
        unsigned expected=r->spi_pins[i];
        if (r->spi_pin_mask&(1U<<i)) expected=YuSpiMux(expected);
        if (!YuNopRead(io,r,address,&value) || value!=expected ||
            !YuLocalPin(r->spi_pins[i]) || r->spi_pins[i]!=YuSpiTouchPinBase(i) ||
            !YuNopRead(io,r,address+YU_CFG,&value) || value!=r->spi_pin_cfg[i] || (value&YU_EN)) goto failed;
    }
    for (unsigned i=0;i<4;i++) {
        unsigned address=YU_SPI_PINS+YU_PAGE*i,wanted=YuSpiMux(r->spi_pins[i]);
        if (r->spi_pin_mask&(1U<<i)) continue;
        r->spi_pin_mask|=1U<<i;
        if (!YuNopWrite(io,r,address,wanted) || !YuNopRead(io,r,address,&value) || value!=wanted) goto failed;
    }
    return 1;
failed:
    r->status|=1;return 0;
}
static unsigned YuSpiPinsRestore(const YuNopIo *io,YuNopResult *r) {
    for (unsigned n=4;n;n--) {
        unsigned i=n-1,address=YU_SPI_PINS+YU_PAGE*i,value=0,cfg=0,bit=1U<<i;
        if (!(r->spi_pin_mask&bit)) continue;
        if (!YuNopRead(io,r,address,&value) || !YuLocalPin(value) ||
            !YuNopRead(io,r,address+YU_CFG,&cfg) || cfg!=r->spi_pin_cfg[i] ||
            (value!=r->spi_pins[i] && (value!=YuSpiMux(r->spi_pins[i]) ||
             !YuNopWrite(io,r,address,r->spi_pins[i]) || !YuNopRead(io,r,address,&value) ||
             value!=r->spi_pins[i]))) r->spi_pin_restore|=bit;
        else r->spi_pin_mask&=~bit;
    }
    return !r->spi_pin_restore && !r->spi_pin_mask;
}
static void YuSpiDmaStop(const YuNopIo *io,YuNopResult *r) {
    if (r->phase==6) return;
    r->phase=5;
    for (unsigned count=2;count;count--) {
        unsigned channel=count-1;
        if (!(r->attempted&(1U<<channel))) continue;
        if (!YuNopRead(io,r,0xa10000+0x80*channel,&r->active[channel]) ||
            !YuNopCommand(io,r,channel,2,3) || !YuNopCommand(io,r,channel,9,1)) {
            r->cleanup|=1U<<channel;
            continue;
        }
        r->reset|=1U<<channel;
    }
    if (!YuNopRead(io,r,0xa130b0,&r->pending) || (r->pending&~1U) ||
        ((r->pending&1) && !YuNopWrite(io,r,0xa130c0,1)) ||
        !YuNopRead(io,r,0xa130b0,&r->ieob) || r->ieob) r->cleanup|=4;
    if (!YuSpiDmaIdle(io,r)) r->cleanup|=8;
    r->safe=!r->cleanup && r->reset==r->attempted;
    if (!r->safe) r->status|=16;
    YuSpiDmaCheck(io,r);
    r->phase=6;
}
static unsigned YuSpiBootEventsReady(const YuNopIo *io,YuNopResult *r,unsigned events) {
    if (!events) return 1;
    if (events!=0x80 || !r->boot_rearm || r->spi_pin_mask!=15) return 0;
    static const unsigned offsets[]={0xc40,0xd40,0x640,0x614,0x644,0xe1c};
    static const unsigned expected[]={0,0,0,0x33c0007e,0x03001e36,0};
    for (unsigned i=0;i<6;i++) {
        unsigned value=0;
        if (!YuNopRead(io,r,YU_SPI_PAGE+offsets[i],&value) || value!=expected[i]) return 0;
    }
    return 1;
}
static void YuSpiDmaPrepare(const YuNopIo *io,YuNopResult *r) {
    unsigned pins[4],value=0;
    r->phase=1;
    for (unsigned pin=0;pin<4;pin++) {
        if (!YuNopRead(io,r,YU_SPI_PINS+YU_PAGE*pin,&pins[pin])) return;
        unsigned cfg=0;
        if (!YuNopRead(io,r,YU_SPI_PINS+YU_PAGE*pin+YU_CFG,&cfg)) return;
        if (r->spi_pin_mask) {
            if (r->spi_pin_mask!=15 || cfg!=r->spi_pin_cfg[pin]) {r->status|=1;return;}
        } else
        {r->spi_pins[pin]=pins[pin];r->spi_pin_cfg[pin]=cfg;}
    }
    r->spi_prepare_gate=1; // All eight pin/IRQ reads succeeded; no writes yet.
    for (unsigned pin=0;pin<4;pin++) {
        if (r->spi_pin_mask) {
            if (pins[pin]!=YuSpiMux(r->spi_pins[pin]) || r->spi_pins[pin]!=YuSpiTouchPinBase(pin)) {r->status|=1;return;}
            continue;
        }
        if (!YuLocalPin(pins[pin]) || (pins[pin]&YU_MUX)) {r->status|=1;return;}
        if (pins[pin]!=YuSpiTouchPinBase(pin) || (r->spi_pin_cfg[pin]&YU_EN)) {r->status|=1;return;}
    }
    r->spi_prepare_gate=2; // Pin predicates passed; inspect initial GENI next.
    if (!YuSpiDmaIdle(io,r) || !YuNopRead(io,r,YU_SPI_PAGE+Y_EVENTS,&value) ||
        !YuSpiBootEventsReady(io,r,value) ||
        !YuNopRead(io,r,YU_SPI_PAGE+Y_PROTOCOL,&value) || ((value>>8)&255)!=1 ||
        !YuNopRead(io,r,YU_SPI_PAGE+Y_DISABLE,&value) || !(value&1) ||
        !YuNopRead(io,r,YU_SPI_PAGE+Y_GSI,&value) || (value&15)!=15 ||
        !YuNopRead(io,r,YU_SPI_PAGE+Y_DMA,&value) || !(value&1)) {r->status|=1;return;}
    r->spi_prepare_gate=3;
    for (unsigned index=0;index<4096;index++) {
        if (io->store(index,YuSpiArenaWord(index,r))) {r->status|=2;return;}
    }
    YuSpiDmaCheck(io,r);
    if (r->status) return;
    r->initialized=1;
    r->spi_prepare_gate=4;
    if (!YuNopRead(io,r,0xa130b0,&value) || value ||
        !YuNopRead(io,r,0xa11010,&r->ev_before) || r->ev_before!=YU_SPI_EV_BASE) {
        r->status|=1;return;
    }
    r->ev_db=YU_SPI_EV_BASE+0x7f0;
    if (!YuNopWrite(io,r,0xa12100,r->ev_db)) goto cleanup;
    r->phase=2;
    for (unsigned channel=0;channel<2;channel++) {
        r->safe=0;r->attempted|=1U<<channel;
        if (!YuNopCommand(io,r,channel,1,2)) goto cleanup;
        r->started|=1U<<channel;
    }
    if (!YuNopRead(io,r,0xa10010,&r->rp_before) || r->rp_before!=0x40000000) {
        r->status|=4;goto cleanup;
    }
    for (unsigned pin=0;pin<4;pin++) {
        if (!YuNopRead(io,r,YU_SPI_PINS+YU_PAGE*pin,&value) || value!=pins[pin]) {
            r->status|=4;goto cleanup;
        }
    }
    r->phase=3;
    r->spi_prepare_gate=5;
    return;
cleanup:
    YuSpiDmaStop(io,r);
}
static void YuSpiDmaConfigure(const YuNopIo *io,YuNopResult *r) {
    if (r->phase!=3 || r->status || r->started!=3 || r->config_captured) {r->status|=1;return;}
    io->barrier();
    if (!YuNopWrite(io,r,0xa12000,0x40000020)) return;
    for (unsigned attempt=0;attempt<100;attempt++) {
        r->event_polls++;
        if (!YuNopRead(io,r,0xa11010,&r->ev_rp)) return;
        if (r->ev_rp==YU_SPI_EV_BASE+16) break;
        if (r->ev_rp!=YU_SPI_EV_BASE) {r->status|=4;return;}
        io->control->delay_ms(1);
    }
    if (r->ev_rp!=YU_SPI_EV_BASE+16) {r->status|=8;r->timeouts++;return;}
    if (!YuNopRead(io,r,0xa10010,&r->rp_after) || r->rp_after!=0x40000020 ||
        !YuNopRead(io,r,0xa10018,&r->wp_after) || r->wp_after!=0x40000020) {r->status|=4;return;}
    io->barrier();
    for (unsigned i=0;i<4;i++) {
        if (io->load(YU_SPI_EV_RING_WORD+i,&r->config_event[i])) {r->status|=2;return;}
        r->event[i]=r->config_event[i];
    }
    r->config_captured=1;
    if (r->config_event[0]!=0x40000010 || r->config_event[1] ||
        r->config_event[2]!=0x04000000 || r->config_event[3]!=0x00220000) r->status|=4;
    if (!YuNopRead(io,r,0xa130b0,&r->pending) || r->pending!=1 ||
        !YuNopWrite(io,r,0xa130c0,1) || !YuNopRead(io,r,0xa130b0,&r->ieob) || r->ieob) r->status|=4;
    YuSpiDmaCheck(io,r);
}
