// SPDX-License-Identifier: BSD-2-Clause
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include "ButtonsWire.h"

static UCHAR ConsumerDescriptor[] = {
    0x05, 0x0C,       // Consumer
    0x09, 0x01,       // Consumer Control
    0xA1, 0x01,       // Application
    0x85, 0x01,       // Report ID 1
    0x09, 0xE9,       // Volume Increment
    0x09, 0xEA,       // Volume Decrement
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0xC0
};

enum { VolumeUp = 1, VolumeDown = 2, Power = 4 };

typedef struct {
    ULONG base, length;
    PUCHAR address;
} ButtonsRange;

typedef struct {
    ButtonsRange ranges[3];
    VHFHANDLE vhf;
    WDFTIMER timer;
    WDFSPINLOCK lock;
    YuButtonsReport report;
    UCHAR candidate, stable, armed, submitted;
    BOOLEAN have_candidate, have_stable;
} Buttons;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(Buttons, GetButtons)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD ButtonsAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE ButtonsPrepare;
static EVT_WDF_DEVICE_RELEASE_HARDWARE ButtonsRelease;
static EVT_WDF_DEVICE_D0_ENTRY ButtonsD0Entry;
static EVT_WDF_DEVICE_D0_EXIT ButtonsD0Exit;
static EVT_WDF_TIMER ButtonsPoll;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL ButtonsControl;

static int Load(void *context, unsigned address, unsigned *word)
{
    Buttons *buttons = context;
    for (unsigned i = 0; i < ARRAYSIZE(buttons->ranges); ++i) {
        const ButtonsRange *range = &buttons->ranges[i];
        if (range->address && address >= range->base &&
            address - range->base <= range->length - sizeof(ULONG)) {
            *word = READ_REGISTER_ULONG((volatile ULONG *)(range->address + (address - range->base)));
            return 0;
        }
    }
    return 1;
}

static int ReadCommand(void *context, unsigned address, unsigned command)
{
    Buttons *buttons = context;
    const ButtonsRange *observer = &buttons->ranges[2];
    if (!observer->address || address < YU_SPMI_OBSERVER ||
        address - YU_SPMI_OBSERVER >= YU_SPMI_OBSERVER_SIZE ||
        (address & 31U) || (command & ~0xFF3U) != (1U << 27))
        return 1;
    WRITE_REGISTER_ULONG((volatile ULONG *)(observer->address + (address - YU_SPMI_OBSERVER)), command);
    return 0;
}

static void WaitUs(void *context)
{
    UNREFERENCED_PARAMETER(context);
    KeStallExecutionProcessor(1);
}

static void SendVolume(Buttons *buttons, UCHAR bits)
{
    if (bits == buttons->submitted)
        return;
    UCHAR data[] = {1, bits};
    HID_XFER_PACKET packet = {data, sizeof(data), 1};
    NTSTATUS status = VhfReadReportSubmit(buttons->vhf, &packet);
    buttons->report.hid_status = (unsigned)status;
    if (NT_SUCCESS(status))
        buttons->submitted = bits;
}

static void ButtonsPoll(WDFTIMER timer)
{
    Buttons *buttons = GetButtons(WdfTimerGetParentObject(timer));
    const YuSpmiIo io = {buttons, Load, ReadCommand, WaitUs};
    YuSpmiSample pon = YuSpmiRead(&io, &buttons->report.bus, YuPonStatus);
    YuSpmiSample gpio = {0};
    if (pon.result != YuSpmiTimeout && pon.result != YuSpmiFault)
        gpio = YuSpmiRead(&io, &buttons->report.bus, YuGpioStatus);
    WdfSpinLockAcquire(buttons->lock);
    buttons->report.samples[YuPonStatus] = pon;
    buttons->report.samples[YuGpioStatus] = gpio;
    if (pon.result != YuSpmiOk || gpio.result != YuSpmiOk) {
        buttons->have_candidate = buttons->have_stable = FALSE;
        buttons->armed = 0;
        buttons->report.button_status = 0;
        SendVolume(buttons, 0);
        // A timed-out observer operation may still be outstanding.
        if (pon.result == YuSpmiTimeout || gpio.result == YuSpmiTimeout ||
            pon.result == YuSpmiFault || gpio.result == YuSpmiFault)
            WdfTimerStop(timer, FALSE);
    } else {
        UCHAR bits = 0;
        if (pon.value & 0x80) bits |= Power;
        if (pon.value & 0x40) bits |= VolumeDown;
        if (!(gpio.value & 1)) bits |= VolumeUp;
        if (buttons->have_candidate && buttons->candidate == bits) {
            UCHAR edges = bits & ~buttons->stable & buttons->armed;
            if (buttons->have_stable) {
                if (edges & Power) ++buttons->report.power_presses;
                if (edges & VolumeUp) ++buttons->report.volume_up_presses;
                if (edges & VolumeDown) ++buttons->report.volume_down_presses;
            }
            buttons->have_stable = TRUE;
            buttons->stable = bits;
            buttons->armed |= (UCHAR)~bits;
            buttons->report.button_status = bits;
            SendVolume(buttons, bits & buttons->armed & (VolumeUp | VolumeDown));
        }
        buttons->candidate = bits;
        buttons->have_candidate = TRUE;
    }
    WdfSpinLockRelease(buttons->lock);
}

static BOOLEAN GpioIsInput(const YuButtonsReport *report)
{
    unsigned id = report->samples[YuGpioId].value;
    unsigned subtype = id >> 8;
    unsigned mode = report->samples[YuGpioMode].value;
    unsigned direction;
    if (subtype >= 0x10 && subtype <= 0x15)
        direction = mode & 3;
    else if (subtype == 1 || subtype == 5 || subtype == 9 || subtype == 13)
        direction = (mode >> 4) & 7;
    else
        return FALSE;
    return (id & 0xFF) == 0x10 && direction == 0 &&
        (report->samples[YuGpioEnable].value & 0x80);
}

static NTSTATUS ButtonsD0Entry(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous)
{
    UNREFERENCED_PARAMETER(previous);
    Buttons *buttons = GetButtons(device);
    YuButtonsReport *report = &buttons->report;
    const YuSpmiIo io = {buttons, Load, ReadCommand, WaitUs};
    RtlZeroMemory(report->samples, sizeof(report->samples));
    YuSpmiDiscover(&io, &report->bus);
    for (unsigned i = 0; i < YuSpmiTargetCount; ++i) {
        report->samples[i] = YuSpmiRead(&io, &report->bus, i);
        if (report->samples[i].result == YuSpmiTimeout || report->samples[i].result == YuSpmiFault)
            break;
    }
    // Expose diagnostics even if firmware left GPIO6 disabled or configured
    // as an output. GPIO setup belongs to a separately verified PMIC change.
    buttons->have_candidate = buttons->have_stable = FALSE;
    buttons->armed = 0;
    report->button_status = 0;
    report->hid_status = STATUS_DEVICE_NOT_READY;
    if (report->samples[YuPonStatus].result == YuSpmiOk &&
        report->samples[YuGpioStatus].result == YuSpmiOk &&
        report->samples[YuPonId].result == YuSpmiOk &&
        report->samples[YuPonId].value == 0x0901 &&
        report->samples[YuGpioId].result == YuSpmiOk &&
        report->samples[YuGpioMode].result == YuSpmiOk &&
        report->samples[YuGpioEnable].result == YuSpmiOk &&
        GpioIsInput(report)) {
        report->hid_status = STATUS_SUCCESS;
        WdfTimerStart(buttons->timer, WDF_REL_TIMEOUT_IN_MS(16));
    }
    return STATUS_SUCCESS;
}

static NTSTATUS ButtonsD0Exit(WDFDEVICE device, WDF_POWER_DEVICE_STATE next)
{
    UNREFERENCED_PARAMETER(next);
    Buttons *buttons = GetButtons(device);
    WdfTimerStop(buttons->timer, TRUE);
    SendVolume(buttons, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS ButtonsRelease(WDFDEVICE device, WDFCMRESLIST translated)
{
    UNREFERENCED_PARAMETER(translated);
    Buttons *buttons = GetButtons(device);
    if (buttons->vhf) {
        VhfDelete(buttons->vhf, TRUE);
        buttons->vhf = NULL;
        buttons->submitted = 0;
    }
    for (unsigned i = 0; i < ARRAYSIZE(buttons->ranges); ++i) {
        ButtonsRange *range = &buttons->ranges[i];
        if (range->address)
            MmUnmapIoSpace(range->address, range->length);
        range->address = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS ButtonsPrepare(WDFDEVICE device, WDFCMRESLIST raw, WDFCMRESLIST translated)
{
    static const ULONG bases[] = {YU_SPMI_CORE, YU_SPMI_CNFG, YU_SPMI_OBSERVER};
    static const ULONG sizes[] = {YU_SPMI_CORE_SIZE, YU_SPMI_CNFG_SIZE, YU_SPMI_OBSERVER_SIZE};
    Buttons *buttons = GetButtons(device);
    if (WdfCmResourceListGetCount(translated) != ARRAYSIZE(bases) ||
        WdfCmResourceListGetCount(raw) != ARRAYSIZE(bases))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (unsigned i = 0; i < ARRAYSIZE(bases); ++i) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR resource = WdfCmResourceListGetDescriptor(translated, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR bus = WdfCmResourceListGetDescriptor(raw, i);
        if (!resource || !bus || resource->Type != CmResourceTypeMemory ||
            bus->Type != CmResourceTypeMemory || bus->u.Memory.Start.QuadPart != bases[i] ||
            resource->u.Memory.Length != sizes[i] || bus->u.Memory.Length != sizes[i])
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        ButtonsRange *range = &buttons->ranges[i];
        range->base = bases[i];
        range->length = sizes[i];
        range->address = MmMapIoSpaceEx(resource->u.Memory.Start, range->length,
            PAGE_NOCACHE | (i == 2 ? PAGE_READWRITE : PAGE_READONLY));
        if (!range->address)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    VHF_CONFIG config;
    VHF_CONFIG_INIT(&config, WdfDeviceWdmGetDeviceObject(device),
                    sizeof(ConsumerDescriptor), ConsumerDescriptor);
    NTSTATUS status = VhfCreate(&config, &buttons->vhf);
    if (NT_SUCCESS(status))
        VhfStart(buttons->vhf);
    return status;
}

static void ButtonsControl(WDFQUEUE queue, WDFREQUEST request, size_t outputLength,
                           size_t inputLength, ULONG control)
{
    UNREFERENCED_PARAMETER(outputLength);
    UNREFERENCED_PARAMETER(inputLength);
    if (control != YU_BUTTONS_IOCTL) {
        WdfRequestComplete(request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }
    YuButtonsReport *report;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(request, sizeof(*report), (void **)&report, NULL);
    if (NT_SUCCESS(status)) {
        Buttons *buttons = GetButtons(WdfIoQueueGetDevice(queue));
        WdfSpinLockAcquire(buttons->lock);
        *report = buttons->report;
        WdfSpinLockRelease(buttons->lock);
        WdfRequestCompleteWithInformation(request, status, sizeof(*report));
    } else {
        WdfRequestComplete(request, status);
    }
}

static NTSTATUS ButtonsAdd(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(driver);
    DECLARE_CONST_UNICODE_STRING(name, YU_BUTTONS_NT_NAME);
    DECLARE_CONST_UNICODE_STRING(link, YU_BUTTONS_LINK);
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;IU)");
    NTSTATUS status = WdfDeviceInitAssignName(init, &name);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceInitAssignSDDLString(init, &sddl);
    if (!NT_SUCCESS(status)) return status;
    WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, FALSE);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = ButtonsPrepare;
    pnp.EvtDeviceReleaseHardware = ButtonsRelease;
    pnp.EvtDeviceD0Entry = ButtonsD0Entry;
    pnp.EvtDeviceD0Exit = ButtonsD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, Buttons);
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    WDFDEVICE device;
    status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;

    Buttons *buttons = GetButtons(device);
    buttons->report.abi = YU_BUTTONS_ABI;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfSpinLockCreate(&attributes, &buttons->lock);
    if (!NT_SUCCESS(status)) return status;

    WDF_TIMER_CONFIG timer;
    WDF_TIMER_CONFIG_INIT_PERIODIC(&timer, ButtonsPoll, 16);
    timer.AutomaticSerialization = FALSE;
    attributes.ExecutionLevel = WdfExecutionLevelDispatch;
    status = WdfTimerCreate(&timer, &attributes, &buttons->timer);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG queue;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = ButtonsControl;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) return status;
    return WdfDeviceCreateSymbolicLink(device, &link);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT object, PUNICODE_STRING registry)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, ButtonsAdd);
    return WdfDriverCreate(object, registry, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
