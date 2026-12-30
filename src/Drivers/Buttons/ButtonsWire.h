// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include "Spmi.h"

#define YU_BUTTONS_ABI 1U
#define YU_BUTTONS_IOCTL CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_DATA)
#define YU_BUTTONS_NT_NAME L"\\Device\\YupeiButtons"
#define YU_BUTTONS_LINK L"\\DosDevices\\Global\\YupeiButtons"
#define YU_BUTTONS_WIN32_NAME L"\\\\.\\YupeiButtons"

typedef struct {
    unsigned abi, power_presses, volume_up_presses, volume_down_presses;
    unsigned button_status, hid_status;
    YuSpmiBus bus;
    YuSpmiSample samples[YuSpmiTargetCount];
} YuButtonsReport;
