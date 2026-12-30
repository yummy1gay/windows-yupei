/* SPDX-License-Identifier: BSD-2-Clause */
DefinitionBlock ("", "SSDT", 2, "XIAOMI", "YPBUTTON", 1)
{
    Scope (\_SB)
    {
        Device (YBTS)
        {
            Name (_HID, "YUPD0016")
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadOnly, 0x0C400000, 0x3000)
                Memory32Fixed (ReadOnly, 0x0C42D000, 0x4000)
                Memory32Fixed (ReadWrite, 0x0C440000, 0x8000)
            })
        }
    }
}
