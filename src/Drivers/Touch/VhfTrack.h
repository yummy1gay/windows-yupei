// SPDX-License-Identifier: MIT
// The pinned strict decoder/tracker and explicit lift, without WDF or hardware.
#pragma once
#include "uke_touch_proto.h"
#include "YupeiPanel.h"
typedef unsigned (*YuVhfSubmit)(void *,const unsigned char *,unsigned);
typedef struct {
    UKE_TOUCH_TRACK_CORE core;
    UKE_TOUCH_CONTACT previous[UKE_TOUCH_MAX_CONTACTS];
    unsigned previousCount,valid,invalid,stale,first,last,haveFrame;
    unsigned submits,submitFailures,tipReports,liftReports,forcedLifts,lastSubmit;
    unsigned lastX,lastY,maxContacts,tracked;
    unsigned long long lastSubmitTick;
    unsigned submitGaps,minGapUs,maxGapUs,gapsOver100ms,continuations;
} YuVhfTrack;
static inline void YuVhfTrackInit(YuVhfTrack *s) {
    unsigned char *p=(unsigned char *)s;for (unsigned i=0;i<sizeof *s;i++) p[i]=0;
    // Native landscape display: the panel's short axis runs bottom to top.
    UkeTouchTrackCoreReset(&s->core,0,1);
}
static inline int YuVhfTrackSend(YuVhfTrack *s,UKE_TOUCH_CONTACT *emit,unsigned count,
                                 unsigned long long tick,YuVhfSubmit submit,void *context,int forced) {
    unsigned char report[UKE_TOUCH_INPUT_REPORT_LEN];
    UkeTouchBuildInputReport(emit,count,YupeiScanTime100us(tick),report);
    s->lastSubmit=submit(context,report,sizeof report);
    if (s->lastSubmit) {s->submitFailures++;return 0;}
    if (s->submits) {
        unsigned long long elapsed=(tick-s->lastSubmitTick)/10;
        unsigned us=elapsed>0xffffffffULL?0xffffffffU:(unsigned)elapsed;
        if (!s->submitGaps || us<s->minGapUs) s->minGapUs=us;
        if (us>s->maxGapUs) s->maxGapUs=us;
        s->submitGaps++;s->gapsOver100ms+=us>100000;
    }
    s->lastSubmitTick=tick;
    unsigned continuing=0;
    for (unsigned i=0;i<count;i++) if (emit[i].TipSwitch)
        for (unsigned j=0;j<s->previousCount;j++)
            if (s->previous[j].ContactId==emit[i].ContactId) continuing=1;
    s->continuations+=continuing;
    s->submits++;s->previousCount=0;unsigned tip=0,lift=0;
    for (unsigned i=0;i<count;i++) {
        if (emit[i].TipSwitch) {
            s->previous[s->previousCount++]=emit[i];tip=1;s->lastX=emit[i].X;s->lastY=emit[i].Y;
        } else lift=1;
    }
    s->tipReports+=tip;s->liftReports+=lift;if (forced && lift) s->forcedLifts++;
    if (s->previousCount>s->maxContacts) s->maxContacts=s->previousCount;
    return 1;
}
static inline int YuVhfTrackFrame(YuVhfTrack *s,const unsigned char *wire,unsigned size,
                                  unsigned long long tick,YuVhfSubmit submit,void *context) {
    unsigned short unused;unsigned char mode;
    if (size!=5450 || !UkeTouchValidateThpPacket(wire+2,5448,&unused,&mode) ||
        !UkeTouchFrameIsTouch(wire+2,5448)) {s->invalid++;return 0;}
    unsigned number=YupeiFrameNumber(wire+2),delta=(number-s->last)&65535;
    if (s->haveFrame && (!delta || delta>=32768)) {s->stale++;return 0;}
    if (!s->haveFrame) s->first=number;
    s->haveFrame=1;s->last=number;s->valid++;
    UKE_TOUCH_CONTACT current[UKE_TOUCH_MAX_CONTACTS],emit[UKE_TOUCH_MAX_CONTACTS];
    uke_u32 count=0,emitCount=0;
    if (!UkeTouchTrackProcessThp(&s->core,wire+2,current,UKE_TOUCH_MAX_CONTACTS,&count)) {s->invalid++;return 0;}
    s->tracked++;
    UkeTouchMergeLiftContacts(s->previous,s->previousCount,current,count,emit,UKE_TOUCH_MAX_CONTACTS,&emitCount);
    if (emitCount) (void)YuVhfTrackSend(s,emit,emitCount,tick,submit,context,0);
    return 1;
}
static inline int YuVhfTrackLift(YuVhfTrack *s,unsigned long long tick,YuVhfSubmit submit,void *context) {
    UKE_TOUCH_CONTACT emit[UKE_TOUCH_MAX_CONTACTS];
    if (!s->previousCount) return 1;
    unsigned count=s->previousCount;
    for (unsigned i=0;i<count;i++) {emit[i]=s->previous[i];emit[i].TipSwitch=0;}
    if (!YuVhfTrackSend(s,emit,count,tick,submit,context,1)) return 0;
    UkeTouchTrackClearSlots(&s->core);return 1;
}
