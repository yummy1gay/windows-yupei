// SPDX-License-Identifier: BSD-2-Clause
// Optional RAM-only trace for a boot without serial or USB. Use the existing
// Linux ramoops console only if its header is valid and it has NOT wrapped.
// Never touch existing log data, the pmsg area, flash or the EFI variables.
#pragma once
#define TRACE_PHYS 0xa3500000ULL
#define TRACE_BYTES 0x200000U
#define TRACE_SIG 0x43474244U
#define TRACE_DATA (TRACE_BYTES-12U)
static inline int YupeiNote(volatile unsigned *header,unsigned stage,unsigned code) {
    static const char digits[]="0123456789ABCDEF";
    static const char row[]="\nYUPEI-LAB-v1 00 00000000\n";
    const unsigned size=sizeof(row)-1;
    if (!header || header[0]!=TRACE_SIG || stage>255) return 0;
    unsigned at=header[2];
    if (header[1]!=at || at>=TRACE_DATA-size) return 0;
    volatile unsigned char *p=(volatile unsigned char *)(header+3)+at;
    for (unsigned i=0;i<14;i++) p[i]=(unsigned char)row[i];
    p[14]=digits[stage>>4];
    p[15]=digits[stage&15];
    p[16]=' ';
    for (unsigned j=0;j<8;j++) p[17+j]=digits[(code>>(28-4*j))&15];
    p[25]='\n';
#if defined(__aarch64__)
    __asm__ volatile ("dsb sy" ::: "memory");
#endif
    header[2]=at+size;
    header[1]=at+size;
#if defined(__aarch64__)
    __asm__ volatile ("dsb sy" ::: "memory");
#endif
    return 1;
}
