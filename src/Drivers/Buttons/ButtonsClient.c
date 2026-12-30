// SPDX-License-Identifier: BSD-2-Clause
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>
#include "ButtonsWire.h"

static BOOL ReadReport(HANDLE device, YuButtonsReport *report)
{
    DWORD bytes = 0;
    return DeviceIoControl(device, YU_BUTTONS_IOCTL, NULL, 0,
                           report, sizeof(*report), &bytes, NULL) &&
           bytes == sizeof(*report) && report->abi == YU_BUTTONS_ABI;
}

static void PrintReport(const YuButtonsReport *report)
{
    printf("Arbiter=%08X Features=%08X BusResult=%u HID=%08X\n",
           report->bus.version, report->bus.features, report->bus.result, report->hid_status);
    for (unsigned i = 0; i < YuSpmiTargetCount; ++i) {
        const YuSpmiMapping *map = &report->bus.map[i];
        const YuSpmiSample *sample = &report->samples[i];
        printf("%-18s PPID=%03X offset=%02X APID=%04X WEE=%02X IRQEE=%02X result=%u status=%08X value=%08X\n",
               YuSpmiTargets[i].name, YuSpmiTargets[i].ppid, YuSpmiTargets[i].offset,
               map->apid, map->owner_ee, map->irq_ee, sample->result, sample->status, sample->value);
    }
    SYSTEM_POWER_STATUS power;
    if (GetSystemPowerStatus(&power))
        printf("Windows power AC=%u batteryFlags=%u chargePercent=%u\n",
               power.ACLineStatus, power.BatteryFlag, power.BatteryLifePercent);
}

int main(int argc, char **argv)
{
    BOOL lock = argc == 2 && !strcmp(argv[1], "--lock");
    if (argc != 1 && !lock) {
        fputs("Usage: YupeiButtons.exe [--lock]\n", stderr);
        return 2;
    }
    HANDLE device = CreateFileW(YU_BUTTONS_WIN32_NAME, GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (device == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Open failed (%lu)\n", (unsigned long)GetLastError());
        return 1;
    }
    YuButtonsReport report;
    if (!ReadReport(device, &report)) {
        fputs("Button driver report unavailable\n", stderr);
        CloseHandle(device);
        return 1;
    }
    PrintReport(&report);
    if (!lock) {
        CloseHandle(device);
        return 0;
    }
    DWORD session;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
        session != WTSGetActiveConsoleSessionId() ||
        !SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)) {
        fputs("Start --lock from the active tablet desktop\n", stderr);
        CloseHandle(device);
        return 1;
    }
    unsigned power = report.power_presses;
    unsigned up = report.volume_up_presses;
    unsigned down = report.volume_down_presses;
    puts("Watching buttons. Close this window to stop the lock action and release the idle requests.");
    fflush(stdout);
    while (ReadReport(device, &report)) {
        if (report.volume_up_presses != up || report.volume_down_presses != down ||
            report.power_presses != power) {
            printf("Power=%u VolUp=%u VolDown=%u HID=%08X\n", report.power_presses,
                   report.volume_up_presses, report.volume_down_presses, report.hid_status);
            fflush(stdout);
        }
        if (report.power_presses != power && session == WTSGetActiveConsoleSessionId() &&
            !LockWorkStation())
            fprintf(stderr, "LockWorkStation returned %lu\n", (unsigned long)GetLastError());
        power = report.power_presses;
        up = report.volume_up_presses;
        down = report.volume_down_presses;
        Sleep(40);
    }
    SetThreadExecutionState(ES_CONTINUOUS);
    CloseHandle(device);
    fputs("Button driver stopped responding\n", stderr);
    return 1;
}
