# Windows 11 ARM64 on Xiaomi Pad 8 (`yupei`)

Experimental native port for Snapdragon 8s Gen 4 (SM8735). Windows 11 Pro 25H2 reached the desktop with **all 8 cores, UFS, touch and buttons working together**.

[Build UEFI and drivers](docs/build.md) · [Boot an existing installation](docs/boot.md)

> Use `fastboot boot` only. Never flash the image. UFS writes require the [exact partition layout](docs/boot.md#partition-layout). A mismatch can overwrite Android data.

## Hardware status

The original build ran on the 8 GB / 128 GB CSOT model (Windows 26200.6584). All four ACPI devices reported PnP code 0. The public rebuild has only been tested on PC.

**OK** = verified on hardware. **EXP** = working with limitations.

| Component | Status | Notes |
| --- | :---: | --- |
| [UEFI / ACPI](src/YupeiPkg) | OK | Boots Windows from the internal ESP. OOBE completed. |
| CPU | OK | 8/8 cores active. See [legacy BCD](docs/boot.md#legacy-bcd) for the original one-core limit. |
| Display | OK | 3200 × 2136 via GOP and Microsoft Basic Display. |
| [UFS](src/Drivers/Ufs) · `YUPD0014` | EXP | Storport detects six LUNs. Windows partition writes tested. Sustained I/O and power loss untested. |
| [SPI / GPI DMA](src/Drivers/TouchBus) · `YUPD0001` | EXP | Touch and UFS use separate SMMU contexts (CB81 and CB82). |
| [NT36532 touch](src/Drivers/Touch) · `YUPD0005` | EXP | Works in OOBE and on the desktop with CSOT firmware. BOE untested. |
| [Buttons](src/Drivers/Buttons) · `YUPD0016` | EXP | Volume keys work. Power locks the session with `YupeiButtons.exe --lock`. |
| Clock | EXP | Starts at the PC's UTC time when packaged. No persistent RTC. |

## Missing drivers and features

- Adreno 825 WDDM acceleration, brightness control and auto-rotation
- WCN7750 Wi-Fi and Bluetooth
- Speakers and microphones
- Battery reporting, charge control and sleep/resume. Charging under Windows is unconfirmed.
- USB-C host, OTG, role switching and video output
- Cameras, motion and light sensors, active pen and keyboard cover

Each Windows boot requires a PC. A normal reboot returns to Android.
