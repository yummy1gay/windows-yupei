// SPDX-License-Identifier: MIT
// Expected bootloader HIBERN8 -> active -> fixed NOP -> HIBERN8.
// Only local GET and standard HIBER EXIT/ENTER. Never reset/retrain/reconfigure PHY.
#pragma once
static void LinkInit(Nop *c,unsigned lo,unsigned hi) {
    unsigned *w=c->report+64;w[0]=0x4c555059;w[1]=1;w[2]=128;w[5]=lo;w[6]=hi;
}
static int LinkWrite(Nop *c,unsigned offset,unsigned value) {
    int allow=(offset==0x90 && (value==1 || value==0x17 || value==0x18)) ||
        (offset==0x94 && (value==0 || value==0x410000 || value==0x410001 || value==0xc10004)) ||
        ((offset==0x98 || offset==0x9c) && value==0) ||
        (offset==0x20 && (value==0x400 || value==0x420 || value==0x440 || value==0x20 || value==0x40));
    if(!allow) return 0;
    c->writes++;WRITE_REGISTER_ULONG((PULONG)(c->maps[HCI]+offset),value);Barrier();return 1;
}
static int LinkCmd(Nop *c,unsigned opcode,unsigned attr,unsigned *value,unsigned record) {
    unsigned *w=c->report+64,bit=opcode==1?0x400:opcode==0x18?0x20:0x40;
    if(w[25] || (R(c,HCI,0x30)&8)!=8 || (R(c,HCI,0x20)&~0x400u)) {w[3]|=1;return 0;}
    LinkWrite(c,0x20,0x400|(opcode==1?0:bit));
    if(R(c,HCI,0x20)&(0x400|bit)) {w[3]|=1;return 0;}
    LinkWrite(c,0x94,attr);LinkWrite(c,0x98,0);LinkWrite(c,0x9c,0);
    w[25]=1;LinkWrite(c,0x90,opcode);
    ULONGLONG until=KeQueryInterruptTime()+20000000ULL;
    while(!((R(c,HCI,0x20)&bit) && (R(c,HCI,0x30)&8)) && KeQueryInterruptTime()<until) Delay();
    unsigned is=R(c,HCI,0x20),hcs=R(c,HCI,0x30),result=R(c,HCI,0x98)&255;
    if(record) {w[record]=result;w[record+1]=hcs;w[record+2]=is;}
    if(!(is&bit) || !(hcs&8)) {w[3]|=2;return 0;}
    w[25]=0;
    if(opcode!=1) LinkWrite(c,0x20,bit);
    if(result || (opcode!=1 && ((hcs>>8)&7)!=1)) {w[3]|=4;return 0;}
    if(value) *value=R(c,HCI,0x9c);
    return 1;
}
static int LinkStates(Nop *c,unsigned at) {
    const unsigned attrs[]={0x410000,0x410001,0xc10004};
    for(unsigned i=0;i<3;i++) if(!LinkCmd(c,1,attrs[i],c->report+64+at+i,0)) return 0;
    return 1;
}
static int LinkBefore(Nop *c) {
    unsigned *w=c->report+64;w[7]=R(c,HCI,0x90);w[26]=c->is;
    // EFI verifies HIBERN8 with final DME_GETs (UIC=1), then leaves UTRL STOP,
    // CB82 disabled and TTBR cleared. ABL's untouched path ends with ENTER17.
    unsigned efi_stopped=c->run==0 && w[7]==1 && !c->sctlr && !c->ttbr && !c->route;
    if(c->ie || (c->is&~0x400u) || (w[7]!=0x17 && !efi_stopped) || !LinkStates(c,8) ||
       w[8]!=1 || w[9]!=1 || w[10]!=1) {w[3]|=1;return 0;}
    w[4]|=1;return 1;
}
static int LinkExit(Nop *c) {
    unsigned *w=c->report+64;
    if(!LinkCmd(c,0x18,0,NULL,11)) {w[3]|=8;return 0;}
    w[28]=1;w[4]|=2;
    if(!LinkStates(c,14) || w[14]<2 || w[15]<2 || w[16]<2 || w[14]!=w[15]) {w[3]|=16;return 0;}
    w[4]|=4;return 1;
}
static int LinkWake(Nop *c) {return LinkBefore(c) && LinkExit(c);}
static void LinkRestore(Nop *c) {
    unsigned *w=c->report+64;
    // Called after UTRL quiescence while private DMA RAM/SMMU are still owned.
    if(!w[28] || w[25] || c->held || w[29]) return;
    if(!LinkCmd(c,0x17,0,NULL,17)) {w[3]|=32;return;}
    w[4]|=8;
    if(!LinkStates(c,20) || w[20]!=1 || w[21]!=1 || w[22]!=1) {w[3]|=64;return;}
    w[4]|=16;
    if(!(w[26]&0x400)) LinkWrite(c,0x20,0x400);
    w[27]=R(c,HCI,0x20);
    if(w[27]!=w[26] || R(c,HCI,0x24)!=c->ie) {w[3]|=128;return;}
    w[29]=1;w[4]|=32;
}
static void LinkFinish(Nop *c) {
    unsigned *w=c->report+64;w[23]=c->reads;w[24]=c->writes;w[31]=Crc(w,124);
}
