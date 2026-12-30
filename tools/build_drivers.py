"""Build the native ARM64 packages. No host installation or device access."""
import argparse
from pathlib import Path
import re
import shutil

from wdk import LLVM, OUT, ROOT, UKE, VERS, WDK, kmdf, step, verify_uke, wdm
from touch_boot import write_bank

SRC = ROOT / 'src/Drivers'
FIRMWARE = ROOT / 'private/touch/novatek_nt36532_yupei_fw_csot.bin'


def inf(name, hid, label, vhf=False):
    content=rf"""; SPDX-License-Identifier: MIT
[Version]
Signature="$WINDOWS NT$"
Class=System
ClassGuid={{4d36e97d-e325-11ce-bfc1-08002be10318}}
Provider=%Provider%
DriverVer=12/16/2026,0.1.0.1
CatalogFile={name}.cat
PnpLockdown=1

[DestinationDirs]
CopyDriver=13
[SourceDisksNames]
1=%Media%,,,
[SourceDisksFiles]
{name}.sys=1

[Manufacturer]
%Provider%=Yupei,NTarm64.10.0...26100
[Yupei.NTarm64.10.0...26100]
%Description%=Install,ACPI\{hid}
[Install.NT]
CopyFiles=CopyDriver
[CopyDriver]
{name}.sys,,,0x00000100
[Install.NT.Services]
AddService={name},0x00000002,Service
[Service]
DisplayName=%Description%
ServiceType=1
StartType=3
ErrorControl=1
ServiceBinary=%13%\{name}.sys
[Install.NT.Wdf]
KmdfService={name},Wdf
[Wdf]
KmdfLibraryVersion=1.33
[Strings]
Provider="Yupei"
Media="Yupei ARM64 development package"
Description="Xiaomi Pad 8 - {label} (experimental)"
"""
    if vhf:
        content = content.replace('[Install.NT.Services]', '[Install.NT.HW]\nAddReg=VhfFilter\n[VhfFilter]\n'
                                  'HKR,,"LowerFilters",0x00010000,"vhf"\n\n[Install.NT.Services]')
    (OUT/name/(name+'.inf')).write_text(content,encoding='ascii',newline='\r\n')


def geometry(text):
    # 256-byte event block plus 5192-byte report. Xiaomi adds 4 protected
    # 32-bit words to a finger packet. The 296-byte trailer stays unchanged.
    mapping={'5432':'5448','5431':'5447','5136':'5152','5472':'5488',
             '5471':'5487','5480':'5496','0x4BF':'0x4C3'}
    return re.sub(r'\b(5432|5431|5136|5472|5471|5480|0x4BF)(?=U?\b)',lambda m:mapping[m[0]],text)


def touch(firmware):
    verify_uke()
    generated = OUT/'nt36532'
    generated.mkdir(parents=True, exist_ok=True)
    write_bank(generated, firmware)
    shutil.copyfile(UKE.parent/'LICENSE', generated/'LICENSE.uke.txt')
    for name in ('uke_touch_proto.c', 'uke_touch_proto.h', 'uke_touch_pen_abi.h', 'touch_pen_abi.h'):
        parent = 'common/include/uke' if name == 'touch_pen_abi.h' else 'uke-touch-hid/src'
        text = geometry((UKE/parent/name).read_text(encoding='utf-8-sig'))
        text = text.replace('../../common/include/uke/touch_pen_abi.h', 'touch_pen_abi.h')
        if name == 'uke_touch_proto.h':
            old = '#define UKE_NVT_FW_CHUNK_BYTES          4096U'
            if text.count(old) != 1:
                raise ValueError('Unexpected Uke protocol revision')
            text = text.replace(old, '#define UKE_NVT_FW_CHUNK_BYTES          896U')
        (generated/name).write_text(text, encoding='utf-8')

    bus, panel = SRC/'TouchBus', SRC/'Touch'
    spb = WDK/'Include'/VERS/'km/spb/1.1'
    stubs = WDK/'Lib'/VERS/'km/arm64/spb/1.1/spbcxstubs.lib'
    kmdf('yupei_spi_gpi', [bus/'Spi.c', bus/'SpiResource.c', bus/'GpiWindows.c'],
         [str(stubs)], [spb])
    inf('yupei_spi_gpi', 'YUPD0001', 'SpbCx GPI transport')
    kmdf('yupei_vhf_direct', [panel/'VhfDirect.c', generated/'uke_touch_proto.c'],
         ['vhfkm.lib'], [generated, panel, spb], ['UKE_KERNEL_BUILD=1'])
    inf('yupei_vhf_direct', 'YUPD0005', 'Novatek NT36532 touch', vhf=True)
    return ['yupei_spi_gpi', 'yupei_vhf_direct']


def buttons():
    name = 'yupei_buttons'
    src = SRC/'Buttons'
    kmdf(name, [src/'Buttons.c'], ['vhfkm.lib'])
    inf(name, 'YUPD0016', 'SPMI hardware buttons', vhf=True)
    step([LLVM/'aarch64-w64-mingw32-clang.exe', '-std=c17', '-Wall', '-Wextra',
          '-Werror', '-O2', '-static', src/'ButtonsClient.c', '-luser32',
          '-o', OUT/'YupeiButtons.exe'], OUT, OUT/'buttons-client.log')
    return [name]


def storage(writable):
    name = 'yupei_ufs_storage'
    src = SRC/'Ufs'
    flags = ['YU_STORAGE_WIN11_UFS=1'] if writable else []
    wdm(name, [src/'StorportDriver.c', src/'StorageBackend.c'], ['storport.lib'], defs=flags)
    text = (src/(name+'.inf')).read_text(encoding='ascii')
    if writable:
        text = text.replace('read-only', 'Windows partition write enabled')
    (OUT/name/(name+'.inf')).write_text(text, encoding='ascii', newline='\r\n')
    return [name]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--component', choices=['all', 'storage', 'touch', 'buttons'], default='all')
    parser.add_argument('--firmware', type=Path, default=FIRMWARE, help='Local CSOT ODM firmware file')
    parser.add_argument('--windows-partition', action='store_true',
                        help='Allow writes on the reference Windows partition only (LUN0, 14988288..30830335)')
    parser.add_argument('--sign', action='store_true', help='Create locally test-signed packages')
    args = parser.parse_args()
    if args.windows_partition and args.component not in ('storage', 'all'):
        parser.error('--windows-partition requires storage')
    components = []
    if args.component in ('all', 'touch'):
        components += touch(args.firmware)
    if args.component in ('all', 'storage'):
        components += storage(args.windows_partition)
    if args.component in ('all', 'buttons'):
        components += buttons()
    if args.sign:
        from sign import sign
        profile = 'windows' if args.windows_partition else 'readonly'
        destination = ROOT / 'out/packages' / args.component / profile
        sign(components, destination)
        if 'yupei_vhf_direct' in components:
            shutil.copyfile(OUT/'nt36532/LICENSE.uke.txt', destination/'LICENSE.uke.txt')
        if 'yupei_buttons' in components:
            shutil.copyfile(OUT/'YupeiButtons.exe', destination/'YupeiButtons.exe')
        print('Packages:', destination)
