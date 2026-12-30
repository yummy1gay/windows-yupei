# Boot Windows from UFS

Requires an unlocked Xiaomi Pad 8 (`yupei`, 8/128 GB), an existing Windows 11 ARM64 installation, Android Platform Tools and a [UEFI build](build.md#uefi). The image contains no installer or partitioning tools.

## Partition layout

> **Data loss risk.** With `--windows-partition`, [Storport](../src/Drivers/Ufs/StorageRequest.h) checks the LUN, capacity and write range. It cannot identify the partition in that range. A different layout can cause Windows to overwrite Android data.

Back up your data and prepare a recovery method. Verify both GPT copies against the table before enabling writes. If you cannot verify them, keep UFS read-only and skip the boot. Do not resize `userdata` using these values.

LUN0 contains 30,830,592 blocks of 4096 bytes. Both LBA endpoints are inclusive.

| GPT | Partition | First LBA | Last LBA |
| ---: | --- | ---: | ---: |
| 35 | `win_esp` (FAT32) | 14917632 | 14984191 |
| 36 | `win_msr` | 14984192 | 14988287 |
| 37 | `windows` (NTFS) | 14988288 | 30830335 |

[UEFI](../src/YupeiPkg/Boot/Boot.c) requires ESP #35 with partition GUID `20D9F9B8-69D1-53F4-A9B7-4966E64C6158`. It reads `\EFI\Microsoft\Boot\bootmgfw.efi` without writing to UFS.

## Windows prerequisites

- Install all four [driver packages](build.md#drivers) from the same `out/packages/all/windows/` build. Set `yupei_ufs_storage` to boot-start (`StartType=0`).
- The target must accept test signatures and trust the matching `yupei.cer`.
- Windows needs KMDF 1.33, SpbCx and VHF. Touch and buttons require `vhf` in `LowerFilters`.

## Legacy BCD

Skip this section if the BCD has no `numproc` limit. ACPI exposes all eight cores.

The original installation had `numproc=1`. All eight cores worked with the following override. It requires the original `BCD-1cpu-ux` and `win_esp-1cpu-ux.img` in `private/legacy/`.

```powershell
$py = ".\.venv\Scripts\python.exe"
& $py tools/build_mu.py --legacy-bcd private/legacy --jobs 6
```

The build verifies the BCD and ESP page. At boot, [UfsBlockIoDxe](../src/YupeiPkg/UfsBlockIoDxe/UfsBlockIoDxe.c) checks the page CRC and changes `1` to `8` in RAM only. The ESP stays unchanged.

## RAM boot

1. Copy your stock `boot_a.img` to `private/backup/` for header validation.
2. Enter fastboot mode, run `fastboot devices` and replace `SERIAL` below with the tablet's serial number.
3. Run **one** block from the repository root before each boot. Packaging sets the initial UTC time.

**Standard BCD**

```powershell
$py = ".\.venv\Scripts\python.exe"
& $py tools/shim.py
if ($LASTEXITCODE -eq 0) { fastboot -s SERIAL boot out/yupei-ram.img }
```

**Verified legacy BCD only**

```powershell
$py = ".\.venv\Scripts\python.exe"
& $py tools/shim.py --legacy-bcd
if ($LASTEXITCODE -eq 0) { fastboot -s SERIAL boot out/yupei-legacy-ram.img }
```

Never use `fastboot flash`. Rebooting returns to Android. Windows writes to NTFS persist.

## Verify on the tablet

Run in Windows PowerShell. Expect `8` processors and four devices with status `OK` and error code `0`.

```powershell
(Get-CimInstance Win32_ComputerSystem).NumberOfLogicalProcessors
Get-CimInstance Win32_PnPEntity |
    Where-Object { $_.PNPDeviceID -match '^ACPI\\YUPD(0001|0005|0014|0016)\\' } |
    Select-Object Name, PNPDeviceID, Status, ConfigManagerErrorCode
```

Test touch and both volume keys. Run `.\YupeiButtons.exe --lock` in the active session to lock Windows with the power button. The client prevents automatic sleep and display timeout until you close it.
