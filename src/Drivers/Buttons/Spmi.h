// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#define YU_SPMI_CORE 0x0C400000U
#define YU_SPMI_CORE_SIZE 0x3000U
#define YU_SPMI_CNFG 0x0C42D000U
#define YU_SPMI_CNFG_SIZE 0x4000U
#define YU_SPMI_OBSERVER 0x0C440000U
// Only the EE0 page is needed for bus 0 on the v7 arbiter.
#define YU_SPMI_OBSERVER_SIZE 0x8000U
#define YU_SPMI_NO_APID 0xFFFFU

typedef enum {
    YuSpmiNotRun, YuSpmiOk, YuSpmiFault, YuSpmiUnsupported,
    YuSpmiNoMapping, YuSpmiTimeout, YuSpmiRejected
} YuSpmiResult;

typedef struct {
    void *context;
    int (*load)(void *, unsigned, unsigned *);
    int (*observer_read_command)(void *, unsigned, unsigned);
    void (*wait_us)(void *);
} YuSpmiIo;

typedef struct {
    unsigned apid, owner_ee, irq_ee;
} YuSpmiMapping;

typedef struct {
    unsigned ppid, offset, bytes;
    char name[20];
} YuSpmiTarget;

enum {
    YuPonStatus, YuGpioStatus, YuPonId, YuGpioId, YuGpioMode, YuGpioEnable,
    YuRtc, YuRepeater, YuAdcId, YuAdcStatus, YuAdcSid, YuAdcChannel,
    YuAdcData, YuBclId, YuSpmiTargetCount
};

static const YuSpmiTarget YuSpmiTargets[YuSpmiTargetCount] = {
    {0x013, 0x10, 1, "PON RT STS"},
    {0x18D, 0x10, 1, "GPIO6 RT STS"},
    {0x013, 0x04, 2, "PON TYPE SUBTYPE"},
    {0x18D, 0x04, 2, "GPIO6 TYPE SUBTYPE"},
    {0x18D, 0x40, 1, "GPIO6 MODE"},
    {0x18D, 0x46, 1, "GPIO6 ENABLE"},
    {0x061, 0x48, 4, "RTC COUNTER"},
    {0x7FD, 0x08, 1, "EUSB2 STATUS"},
    {0x090, 0x04, 2, "VADC TYPE SUBTYPE"},
    {0x090, 0x46, 1, "VADC STATUS1"},
    {0x090, 0x4F, 1, "VADC SID"},
    {0x090, 0x54, 1, "VADC CHANNEL"},
    {0x090, 0x5C, 2, "VADC RAW SLOT0"},
    {0x747, 0x04, 2, "PM7550BA BCL ID"},
};

typedef struct {
    unsigned version, features, count, result;
    YuSpmiMapping map[YuSpmiTargetCount];
} YuSpmiBus;

typedef struct {
    unsigned result, status, value;
} YuSpmiSample;

static inline void YuSpmiDiscover(const YuSpmiIo *io, YuSpmiBus *bus)
{
    bus->version = bus->features = bus->count = 0;
    bus->result = YuSpmiFault;
    for (unsigned j = 0; j < YuSpmiTargetCount; ++j)
        bus->map[j] = (YuSpmiMapping){YU_SPMI_NO_APID, 0xFF, 0xFF};
    if (io->load(io->context, YU_SPMI_CORE, &bus->version))
        return;
    // The v8 format uses different resources and is not described by this DT.
    bus->result = YuSpmiUnsupported;
    if (bus->version < 0x70000000U || bus->version >= 0x80000000U)
        return;
    bus->result = YuSpmiFault;
    if (io->load(io->context, YU_SPMI_CORE + 4, &bus->features))
        return;
    bus->count = bus->features & 0x7FFU;
    bus->result = YuSpmiUnsupported;
    if (!bus->count || bus->count > 1024)
        return;

    bus->result = YuSpmiFault;
    for (unsigned apid = 0; apid < bus->count; ++apid) {
        unsigned word, owner;
        if (io->load(io->context, YU_SPMI_CORE + 0x2000U + 4U * apid, &word))
            return;
        if (!word)
            continue;
        for (unsigned j = 0; j < YuSpmiTargetCount; ++j) {
            if (((word >> 8) & 0xFFFU) != YuSpmiTargets[j].ppid)
                continue;
            if (io->load(io->context, YU_SPMI_CNFG + 4U * apid, &owner))
                return;
            owner &= 7U;
            YuSpmiMapping *map = &bus->map[j];
            // Prefer a mapping owned by the AP (EE0). IRQ ownership is tracked
            // separately and never used to claim or acknowledge an interrupt.
            if (map->apid == YU_SPMI_NO_APID || owner == 0) {
                map->apid = apid;
                map->owner_ee = owner;
            }
            if (word & (1U << 24))
                map->irq_ee = owner;
        }
    }
    bus->result = YuSpmiOk;
}

static inline YuSpmiSample YuSpmiRead(const YuSpmiIo *io, const YuSpmiBus *bus,
                                      unsigned index)
{
    YuSpmiSample sample = {bus->result, 0, 0};
    if (index >= YuSpmiTargetCount)
        sample.result = YuSpmiUnsupported;
    if (sample.result != YuSpmiOk)
        return sample;
    unsigned apid = bus->map[index].apid;
    if (apid >= bus->count) {
        sample.result = YuSpmiNoMapping;
        return sample;
    }
    const YuSpmiTarget *target = &YuSpmiTargets[index];
    unsigned base = YU_SPMI_OBSERVER + 0x20U * apid;
    // v7 EXT_READL. Observer CMD is the only MMIO store in the entire
    // transport. SID and peripheral are selected by the APID, never by data.
    unsigned command = (1U << 27) | (target->offset << 4) | (target->bytes - 1U);
    sample.result = YuSpmiFault;
    if (io->load(io->context, base + 8U, &sample.status) ||
        io->observer_read_command(io->context, base, command))
        return sample;
    for (unsigned i = 0; i < 1000; ++i) {
        if (io->load(io->context, base + 8U, &sample.status))
            return sample;
        if (sample.status & 1U) {
            if (sample.status & 0xEU) {
                sample.result = YuSpmiRejected;
                return sample;
            }
            if (io->load(io->context, base + 0x18U, &sample.value))
                return sample;
            sample.value &= 0xFFFFFFFFU >> (32U - 8U * target->bytes);
            sample.result = YuSpmiOk;
            return sample;
        }
        io->wait_us(io->context);
    }
    sample.result = YuSpmiTimeout;
    return sample;
}
