# Build on Windows x64

Run PowerShell from the repository root. Use a short path without spaces.

## Prerequisites

Install Git, Python 3.13 x64, Windows SDK 10.0.26100.0 and Visual Studio Build Tools with MSVC x86/x64, NMAKE and LINK. Use the default Build Tools location under `Program Files (x86)`.

```powershell
py -3.13 -m venv .venv
$py = ".\.venv\Scripts\python.exe"
& $py -m pip install -r requirements.txt
New-Item -ItemType Directory -Force external, private\backup, private\touch | Out-Null
```

| Target | Dependency | Expected path |
| --- | --- | --- |
| All | LLVM-MinGW x64 UCRT, Clang 23 | `external/llvm-mingw-20261215-ucrt-x86_64/bin/clang-23.exe` |
| UEFI | Extracted NuGet `edk2-acpica-iasl` 20230628.0.1 | `external/edk2-acpica-iasl/edk2-acpica-iasl/Windows-x86/iasl.exe` |
| Drivers | Extracted NuGet `Microsoft.Windows.WDK.ARM64` 10.0.26100.6584 | `external/microsoft.windows.wdk.arm64/c/` with `Include` and `Lib` |
| Test signing | SDK SignTool and the original WDK x64 archive | `external/microsoft.windows.wdk.x64.10.0.26100.6584.nupkg` |

Keep only one LLVM-MinGW version in `external/`.

## UEFI

```powershell
git clone https://github.com/Project-Silicium/Mu-Silicium.git external/Mu-Silicium
git -C external/Mu-Silicium checkout --detach 8c9db110c7676e63c0ced63fe86815028ad84793
git -C external/Mu-Silicium submodule update --init --recursive -- Common/Mu Common/Mu_OEM_Sample Mu_Basecore Silicium-ACPI Silicon/Silicium/OpensslPkg/Library/OpensslLib/openssl

git clone https://github.com/tianocore/edk2.git external/edk2
git -C external/edk2 checkout --detach 2970e5699ba6267f3384ffab20f96647578aebc8
git -C external/edk2 submodule update --init -- BaseTools/Source/C/BrotliCompress/brotli

& $py tools/build_basetools.py
& $py tools/build_mu.py --jobs 6
```

Build BaseTools once per EDK II revision. `build_mu.py` generates ACPI tables and writes `out/mu/Build/Yupei/RELEASE_CLANGPDB/FV/YUPEI.fd`. See [RAM boot](boot.md#ram-boot) for packaging.

## Drivers

| Component | Packages |
| --- | --- |
| `storage` | `yupei_ufs_storage` (boot-start Storport miniport) |
| `touch` | `yupei_spi_gpi` (SpbCx) and `yupei_vhf_direct` (VHF) |
| `buttons` | `yupei_buttons` (SPMI/VHF) and `YupeiButtons.exe` |

### Touch dependencies

Only `touch` and `all` require Uke and CSOT firmware.

```powershell
git clone https://github.com/MuxYang/uke-woa-repository.git external/uke-woa
git -C external/uke-woa checkout --detach cb99120712972bd9bf387f4e9e4ce29d3ceb105d
```

Copy `/odm/firmware/novatek_nt36532_yupei_fw_csot.bin` from your Android firmware to `private/touch/` or pass `--firmware <path>`.

The firmware must be 245,760 bytes with SHA-256 `afa84f00c81d51b34fa2d0d1dcace1646d808d577732a96847435834c419798c`.

The generated header and `yupei_vhf_direct.sys` embed the firmware. Keep both private unless you have redistribution rights.

### Build packages

UFS defaults to read-only. To build a subset, add `--component storage`, `--component touch` or `--component buttons`.

```powershell
& $py tools/build_drivers.py --sign
```

An installed Windows system needs write access. **Verify the [partition layout](boot.md#partition-layout) before enabling writes.**

```powershell
& $py tools/build_drivers.py --windows-partition --sign
```

| Build | Output |
| --- | --- |
| Unsigned SYS and INF (omit `--sign`) | `out/drivers/` |
| Test-signed, read-only | `out/packages/<component>/readonly/` |
| Test-signed, Windows partition writable | `out/packages/all/windows/` |

The default component is `all`. Each `--sign` run validates the INFs and creates a new test certificate. Save the packages, `yupei.cer` and `manifest.json` together before rebuilding.
