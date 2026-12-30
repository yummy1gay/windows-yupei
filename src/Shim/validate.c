// SPDX-License-Identifier: BSD-2-Clause
// Validate the exact boot-time board and memory layout before the first
// framebuffer, handoff or firmware write. Disabled regions are not reclaimed.
#include "validate.h"

static const struct region required[]={
    {FD_ADDR,FD_LEN}, {0xa760d000,0x44000}, {0xbc000000,0x18000000},
    {0xdc000000,0x17000000}, {MEDIA,MEDIA_LEN}, {0x8c0000000,0x130000000},
};
enum { RANGES=sizeof(required)/sizeof(required[0]) };

static u32 be32(const u8 *s) {
    return (u32)s[0]<<24|(u32)s[1]<<16|(u32)s[2]<<8|s[3];
}
static u64 be64(const u8 *s) { return ((u64)be32(s)<<32)|be32(s+4); }
static int equals(const u8 *p,u32 n,const char *s) {
    u32 i=0;
    while (i<n && s[i] && p[i]==(u8)s[i]) i++;
    return i<n && !s[i] && !p[i];
}
static int in_list(const u8 *p,u32 n,const char *s) {
    for (u32 j=0;j<n;j++)
        if ((!j || !p[j-1]) && equals(p+j,n-j,s)) return 1;
    return 0;
}
static int overlaps(u64 a,u64 b,u64 x,u64 y) {
    return a+b<a || x+y<x || (a<x+y && x<a+b);
}
static int denied(u64 a,u64 b) {
    if (!b) return 0;
    for (u32 i=0;i<RANGES;i++)
        if (overlaps(a,b,required[i].address,required[i].size)) return 1;
    return overlaps(a,b,SPLASH,SPLASH_LEN);
}
enum role { OTHER, ROOT, MEMORY, RESERVED, EXCLUDE, PANEL, SOC, PSCI, CHOSEN, GIC, RAMOOPS,
            SGCC, STILE, SQUPE, SSPI, SNVT, SGPI, SSMMU };
static enum role child(enum role parent,const u8 *name,u32 n) {
    if (parent==ROOT) {
        if (equals(name,n,"memory")) return MEMORY;
        if (equals(name,n,"reserved-memory")) return RESERVED;
        if (equals(name,n,"soc")) return SOC;
        if (equals(name,n,"chosen")) return CHOSEN;
    }
    if (parent==RESERVED) {
        if (equals(name,n,"splash_region")) return PANEL;
        if (equals(name,n,"ramoops_region")) return RAMOOPS;
        return EXCLUDE;
    }
    if (parent==SOC) {
        if (equals(name,n,"psci")) return PSCI;
        if (equals(name,n,"interrupt-controller@17100000")) return GIC;
    }
    return OTHER;
}
int validate_tree(const u8 *fdt,u64 available,u64 fdt_address,u64 self,u64 bytes) {
    if (!fdt || available<40 || be32(fdt)!=0xd00dfeed || be32(fdt+20)!=17) return 1;
    u32 total=be32(fdt+4),start=be32(fdt+8),names=be32(fdt+12),rsv=be32(fdt+16);
    u32 nsize=be32(fdt+32),tsize=be32(fdt+36);
    if (total>available || total>0x200000 || total<40 || start<40 || names<40 || start>=total ||
        names>=total || rsv<40 || rsv>=total || nsize>total-names || tsize>total-start ||
        !nsize || !tsize || rsv>=start || names<start+tsize ||
        (start&3) || (rsv&7) || (fdt_address&7) || !bytes || bytes>0xd000000 || (self&0x1fffff) ||
        denied(self,bytes) || denied(fdt_address,total) || overlaps(fdt_address,total,0xa3500000,0x400000) ||
        overlaps(self,bytes,fdt_address,total)) return 2;
    for (;;) {
        if (rsv>start-16) return 3;
        u64 a=be64(fdt+rsv), b=be64(fdt+rsv+8);
        rsv+=16;
        if (!a && !b) break;
        if (denied(a,b) || (b && overlaps(self,bytes,a,b))) return 4;
    }
    u32 stack[40], depth=0, stop=start+tsize;
    u32 bits=0,memory=0,root=0;
    u64 init_start=0,init_end=0;
    for (u32 pos=start;pos+4<=stop;) {
        u32 token=be32(fdt+pos); pos+=4;
        if (token==4) continue;
        if (token==9 && depth==0) {
            if (bits!=0x3fff || memory!=((1U<<(RANGES+3))-1)) return 5;
            if (init_start || init_end) {
                if (!init_start || init_end<=init_start || denied(init_start,init_end-init_start) ||
                    overlaps(self,bytes,init_start,init_end-init_start) ||
                    overlaps(0xa3500000,0x400000,init_start,init_end-init_start) ||
                    overlaps(fdt_address,total,init_start,init_end-init_start)) return 6;
            }
            return 0;
        }
        if (token==1) {
            if (depth>=40) return 7;
            u32 begin=pos;
            while (pos<stop && fdt[pos]) pos++;
            if (pos>=stop || (!depth && (pos!=begin || root++))) return 8;
            stack[depth]=depth ? child(stack[depth-1],fdt+begin,pos+1-begin) : ROOT;
            depth++;
            pos=(pos+4)&~3U;
            continue;
        }
        if (!depth) return 9;
        if (token==2) { depth--; continue; }
        if (token!=3 || pos+8>stop) return 10;
        u32 length=be32(fdt+pos),off=be32(fdt+pos+4); pos+=8;
        if (off>=nsize || length>stop-pos) return 11;
        const u8 *v=fdt+pos,*key=fdt+names+off;
        pos=(pos+length+3)&~3U;
        u32 role=stack[depth-1];
#define KEY(s) equals(key,nsize-off,s)
        if (role==ROOT && KEY("model") && equals(v,length,"Qualcomm Technologies, Inc. Yupei based on SM8735")) bits|=1;
        if (role==ROOT && KEY("compatible") && in_list(v,length,"qcom,tunap")) bits|=2;
        if (role==PSCI && KEY("method") && equals(v,length,"smc")) bits|=4;
        if (role==PANEL && KEY("reg") && length==16 && be64(v)==SPLASH && be64(v+8)==SPLASH_LEN) bits|=8;
        if (role==RAMOOPS) {
            if (KEY("compatible") && length==8 && equals(v,length,"ramoops")) bits|=1024;
            else if (KEY("reg") && length==16 && be64(v)==0xa3500000 && be64(v+8)==0x400000) bits|=2048;
            else if (KEY("console-size") && length==4 && be32(v)==0x200000) bits|=4096;
            else if (KEY("pmsg-size") && length==4 && be32(v)==0x200000) bits|=8192;
            else if (!KEY("phandle") && !KEY("linux,phandle")) return 17;
        }
        if ((role==ROOT || role==RESERVED) && length==4 && be32(v)==2) {
            if (KEY("#address-cells")) bits|=role==ROOT ? 16 : 64;
            if (KEY("#size-cells")) bits|=role==ROOT ? 32 : 128;
        }
        if (role==GIC && KEY("reg") && length==16 && be32(v)==0x17100000 && be32(v+4)==0x10000 &&
            be32(v+8)==0x17180000 && be32(v+12)==0x200000) bits|=256;
        if (role==GIC && KEY("redistributor-stride") &&
            ((length==4 && be32(v)==0x40000) || (length==8 && be64(v)==0x40000))) bits|=512;
        if (role==CHOSEN) {
            if (KEY("linux,initrd-start") || KEY("linux,initrd-end")) {
                if (length!=8 && length!=4) return 12;
                u64 val=length==8?be64(v):be32(v);
                if (KEY("linux,initrd-start")) init_start=val; else init_end=val;
            }
        }
        if ((role==MEMORY || role==EXCLUDE || role==RAMOOPS) && KEY("reg")) {
            if (length%16) return 13;
            for (u32 i=0;i<length;i+=16) {
                u64 a=be64(v+i), b=be64(v+i+8);
                if (a+b<a) return 14;
                if (!b) continue;
                if (role!=MEMORY) {
                    if (denied(a,b) || overlaps(self,bytes,a,b) ||
                        (role!=RAMOOPS && overlaps(a,b,0xa3500000,0x400000))) return 15;
                } else {
                    for (u32 j=0;j<RANGES;j++)
                        if (a<=required[j].address && required[j].address+required[j].size<=a+b) memory|=1U<<j;
                    if (a<=self && self+bytes<=a+b) memory|=1U<<RANGES;
                    if (a<=SPLASH && SPLASH+SPLASH_LEN<=a+b) memory|=1U<<(RANGES+1);
                    if (a<=fdt_address && fdt_address+total<=a+b) memory|=1U<<(RANGES+2);
                }
            }
        }
#undef KEY
    }
    return 16;
}
