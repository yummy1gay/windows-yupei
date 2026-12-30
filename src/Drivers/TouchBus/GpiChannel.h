// SPDX-License-Identifier: BSD-2-Clause
// State and register operations for the GPI channels.
#pragma once
#include "GpiControl.h"
#define YU_SPI_BUFFER_WORDS 2U
typedef struct {
    const YuControlIo *control;
    unsigned (*load)(unsigned,unsigned *);
    unsigned (*store)(unsigned,unsigned);
    void (*barrier)(void);
} YuNopIo;
typedef struct {
    unsigned status,phase,safe,attempted,started,reset,reads,writes,traps,fault;
    unsigned rp_before,rp_after,wp_after,rx_rp,ev_rp,ieob;
    unsigned guards_bad,memory_bad,initialized,polls,timeouts,memreads,last_state,cleanup;
    unsigned active[2],first_bad;
    unsigned event[4],event_captured,pending,ev_before,ev_db,event_polls,event_errors;
    unsigned rx_data,rx_wp;
    unsigned config_captured,config_event[4];
    unsigned raw_event_start,raw_event_count,raw_event_mask,raw_events[16],raw_rx_data;
    unsigned rx_event[4],rx_event_first;
    unsigned spi_index,spi_completed,spi_events[YU_SPI_TRANSFERS][8],spi_rx[YU_SPI_TRANSFERS*YU_SPI_BUFFER_WORDS];
    unsigned rx_high,spi_pins[4],spi_pin_cfg[4],spi_pin_mask,spi_pin_restore,spi_prepare_gate;
    unsigned boot_offset,boot_length,boot_probe,boot_crc,boot_events,boot_rearm,boot_rx[11];
} YuNopResult;
static int YuNopRead(const YuNopIo *io,YuNopResult *r,unsigned a,unsigned *v) {
    r->reads++;
    if (!io->control->read(a,v)) return 1;
    r->status|=2;r->traps++;if (!r->fault) r->fault=a;return 0;
}
static int YuNopWrite(const YuNopIo *io,YuNopResult *r,unsigned a,unsigned v) {
    r->writes++;
    if (!io->control->write(a,v)) return 1;
    r->status|=2;r->traps++;if (!r->fault) r->fault=a;return 0;
}
static int YuNopAck(const YuNopIo *io,YuNopResult *r,unsigned c) {
    unsigned irq=0,bit=1U<<c;
    if (!YuNopRead(io,r,YU_CTL_CH_IRQ,&irq)) return 0;
    if (irq&~3U) {r->status|=4;return 0;}
    if (!(irq&bit)) return 1;
    return YuNopWrite(io,r,YU_CTL_CH_CLR,bit) && YuNopRead(io,r,YU_CTL_CH_IRQ,&irq) && !(irq&bit);
}
static int YuNopCommand(const YuNopIo *io,YuNopResult *r,unsigned c,unsigned opcode,unsigned wanted) {
    if (!YuNopAck(io,r,c) || !YuNopWrite(io,r,YU_CTL_CH_CMD,(opcode<<24)|c)) return 0;
    for (unsigned i=0;i<100;i++) {
        unsigned value=0,irq=0;r->polls++;
        if (!YuNopRead(io,r,0xa10000+0x80*c,&value) || !YuNopRead(io,r,YU_CTL_CH_IRQ,&irq)) return 0;
        r->last_state=(value>>20)&15;
        if (r->last_state==wanted && (irq&(1U<<c))) return YuNopAck(io,r,c);
        io->control->delay_ms(1);
    }
    r->status|=8;r->timeouts++;return 0;
}
