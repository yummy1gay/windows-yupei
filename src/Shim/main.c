// SPDX-License-Identifier: BSD-2-Clause
#include "validate.h"
#include "Trace.h"
#pragma GCC visibility push(hidden)
extern const u8 _start[], __end[], __payload[], __disk[];
extern void reset(void) __attribute__((noreturn));
extern void enter_mu(u64) __attribute__((noreturn));
#pragma GCC visibility pop

static void wait_ms(u32 milliseconds) {
    u64 frequency,now,first;
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(frequency));
    __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(first));
    if (frequency<1000 || frequency>1000000000) reset();
    do {
        __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(now));
    } while (now-first < (frequency*milliseconds)/1000);
}

static void rect(u32 x,u32 y,u32 w,u32 h,u32 rgb) {
    volatile u32 *fb=(volatile u32 *)SPLASH;
    for (u32 j=y;j<y+h;j++)
        for (u32 i=x;i<x+w;i++) fb[3200*j+i]=rgb;
}

static void badge(u32 color) {
    // YUPEI. Remains legible even with red and blue channels swapped.
    static const u8 glyphs[5][7]={
        {17,17,10,4,4,4,4}, {17,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {31,16,16,30,16,16,31}, {31,4,4,4,4,4,31}
    };
    rect(960,760,1280,616,0x101722);
    rect(960,760,1280,12,color);
    for (u32 g=0;g<5;g++)
        for (u32 r=0;r<7;r++)
            for (u32 c=0;c<5;c++)
                if (glyphs[g][r] & (16U>>c)) rect(1072+224*g+32*c,898+32*r,32,32,0xf2f6ff);
    __asm__ volatile ("dsb sy" ::: "memory");
}


static u32 hash32(const u8 *ptr,u32 bytes) {
    u32 result=~0U;
    while (bytes--) {
        result^=*ptr++;
        for (u32 j=0;j<8;j++) result=(result>>1)^((0U-(result&1U))&0xedb88320U);
    }
    return ~result;
}

void shim_main(const u8 *tree) {
    u64 level,state;
    __asm__ volatile ("mrs %0, CurrentEL" : "=r"(level));
    if (level==4) __asm__ volatile ("mrs %0, SCTLR_EL1" : "=r"(state));
    else if (level==8) __asm__ volatile ("mrs %0, SCTLR_EL2" : "=r"(state));
    else reset();
    if ((state&5) || (u64)tree<0x80000000ULL || ((u64)tree&7) ||
        (u64)tree>=0xa00000000ULL) reset();
    if (validate_tree(tree,0x200000,(u64)tree,(u64)_start,(u64)__end-(u64)_start)) reset();
    YupeiNote((volatile unsigned *)TRACE_PHYS,1,(u32)level);
    badge(0x71ebbc);
    if ((u64)__disk-(u64)__payload!=FD_LEN || hash32(__payload,FD_LEN)!=FIRMWARE_CRC) {
        badge(0xff6644);
        wait_ms(3000);
        reset();
    }
    volatile u64 *dst=(volatile u64 *)FD_ADDR;
    const u64 *src=(const u64 *)__payload;
    for (u32 i=0;i<FD_LEN/8;i++) dst[i]=src[i];
    __asm__ volatile ("dsb sy" ::: "memory");
    if (hash32((const u8 *)FD_ADDR,FD_LEN)!=FIRMWARE_CRC) reset();
    volatile u64 *handoff=(volatile u64 *)HANDOFF;
    handoff[0]=0x4d41524945505559ULL; // YUPEIRAM
    handoff[1]=1;
    for (u32 i=2;i<8;i++) handoff[i]=0;
    handoff[7]=YUPEI_HOST_EPOCH;
    rect(1084,1240,1032,30,0x96bcff);
    YupeiNote((volatile unsigned *)TRACE_PHYS,3,(u32)handoff[3]);
    wait_ms(1100);
    enter_mu(FD_ADDR);
}
