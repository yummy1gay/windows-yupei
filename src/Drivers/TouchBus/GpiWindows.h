// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <ntddk.h>
#include <wdf.h>
#include "GpiSpan.h"
// Kernel-only diagnostic finish; no addresses or operation selectors.
#define YU_GPI_FINISH_IOCTL 0x0022e098U
NTSTATUS YuGpiPrepare(WDFDEVICE owner,WDFCMRESLIST raw,WDFCMRESLIST translated);
NTSTATUS YuGpiTransfer(WDFDEVICE owner,const UCHAR *tx,UCHAR *rx,ULONG bytes);
NTSTATUS YuGpiPowerDown(WDFDEVICE owner);
NTSTATUS YuGpiRelease(WDFDEVICE owner);
NTSTATUS YuGpiFinish(WDFDEVICE owner,const unsigned nonce[2],unsigned report[96]);
NTSTATUS YuGpiCaptureReport(WDFDEVICE owner,const unsigned nonce[2],unsigned report[32]);
