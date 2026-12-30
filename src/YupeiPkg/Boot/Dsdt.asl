DefinitionBlock ("", "DSDT", 2, "XIAOMI", "YPUFSTCH", 1)
{
    Scope (\_SB)
    {
        Device (CP00)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x00)
        }
        Device (CP01)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x01)
        }
        Device (CP02)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x02)
        }
        Device (CP03)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x03)
        }
        Device (CP04)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x04)
        }
        Device (CP05)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x05)
        }
        Device (CP06)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x06)
        }
        Device (CP07)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x07)
        }
        Device (YUST) {
            Name (_HID, "YUPD0014")
            Name (_UID, Zero)
            // Conservatively request noncached CPU common buffers: our private
            // SMMU aperture uses Normal-NC (MAIR=0x44), as on the board. The native
            // DT supports coherence; this development aperture does not use it.
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadOnly, 0x00177000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x01D84000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x15000000, 0x00002000)
                Memory32Fixed (ReadOnly, 0x15080000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x150D2000, 0x00001000)
                Memory32Fixed (ReadOnly, 0x0019E000, 0x00001000)
                // /soc/ufshc@1d84000: SPI265 + 32, IRQ_TYPE_LEVEL_HIGH.
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) {297}
            })
        }
        Device (YSP4)
        {
            Name (_HID, "YUPD0001")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A10000, 0x14000)
                Memory32Fixed (ReadWrite, 0x150D1000, 0x1000)
                Memory32Fixed (ReadWrite, 0x00A90000, 0x4000)
                Memory32Fixed (ReadWrite, 0x0F110000, 0x4000)
                Memory32Fixed (ReadOnly, 0x00118000, 0x1000)
                Memory32Fixed (ReadOnly, 0x00123000, 0x1000)
                Memory32Fixed (ReadWrite, 0x00152000, 0x1000)
            })
        }
        Device (YVT0)
        {
            Name (_HID, "YUPD0005")
            Name (_UID, Zero)
            Name (_STA, 0x0F)
            Name (_DEP, Package () {YSP4})
            Name (_CRS, ResourceTemplate ()
            {
                SpiSerialBusV2 (0, PolarityLow, FourWireMode, 8, ControllerInitiated,
                                19200000, ClockPolarityLow, ClockPhaseFirst,
                                "\\_SB.YSP4", 0, ResourceConsumer, , Exclusive)
                Memory32Fixed (ReadOnly, 0x0F11B000, 0x1000)
                Memory32Fixed (ReadWrite, 0x0B22030C, 4)
                Memory32Fixed (ReadWrite, 0x1740011C, 4)
                Memory32Fixed (ReadOnly, 0x0B221000, 4)
                Memory32Fixed (ReadWrite, 0x0F14E000, 0x1000)
                Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive) {399}
            })
        }
    }
}
