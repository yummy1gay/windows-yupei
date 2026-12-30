// SPDX-License-Identifier: MIT
#pragma once
#include "uke_touch_proto.h"

// P82, nt36xxx.c, nvt_get_xm_htc_poll_info(). Count excludes address,
// dummy byte and the 256-byte event block. Read it again on every resume.
#define YUPEI_POLL_INFO 0x001093D8U
#define YUPEI_POLL_BYTES 39U
// HID Scan Time uses100us units and wraps at16bits. Derive it from a host
// monotonic100ns clock; a fixed per-frame increment loses IRQ/drop/idle gaps.
static uke_u16 YupeiScanTime100us(uke_u64 interrupt_time100ns)
{
    return (uke_u16)(interrupt_time100ns/1000U);
}
// Call only after strict full-packet validation. P82 head_count at H+2 is
// distinct from frame_no at H+28 (nt36xxx.c, native bounded stream evidence).
static uke_u16 YupeiFrameNumber(const uke_u8 *frame)
{
    const uke_u8 *h=frame+UKE_TOUCH_THP_HDR_OFFSET;
    return (uke_u16)(h[28]+((uke_u16)h[29]<<8));
}
