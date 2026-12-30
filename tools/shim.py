"""Wrap the built firmware in a temporary Android v4 RAM boot image."""
import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'out'
SRC = ROOT / 'src/Shim'


def build(stock_boot, legacy=False):
    with stock_boot.open('rb') as source:
        origin = source.read(4096 + 64)
    if (origin[:8] != b'ANDROID!' or struct.unpack_from('<I', origin, 40)[0] != 4 or
            struct.unpack_from('<I', origin, 20)[0] != 1584 or origin[4096+56:4096+60] != b'ARM\x64'):
        raise ValueError('Unexpected tablet boot layout')
    llvm = next((ROOT/'external').glob('llvm-mingw-*/bin'))
    project = 'YupeiLegacy' if legacy else 'Yupei'
    base = OUT/'shim'/project
    base.mkdir(exist_ok=True, parents=True)
    firmware = OUT/'mu/Build'/project/'RELEASE_CLANGPDB/FV/YUPEI.fd'
    data = firmware.read_bytes()
    if len(data) != 0x300000 or data[40:44] != b'_FVH':
        raise ValueError('Invalid UEFI firmware volume')
    flags=['--target=aarch64-none-elf','-march=armv8-a','-mgeneral-regs-only','-mstrict-align',
           '-fno-stack-protector','-fno-asynchronous-unwind-tables','-ffreestanding','-fpie','-fno-builtin',
           '-ffunction-sections','-fdata-sections','-Oz','-Wall','-Wextra','-Werror']
    flags += [f'-DFIRMWARE_CRC={zlib.crc32(data)}U', f'-DYUPEI_HOST_EPOCH={int(time.time())}ULL']
    payload = base/'payload.S'
    payload.write_text(f'.section .payload,"a",@progbits\n.incbin "{firmware.as_posix()}"\n', encoding='utf-8')
    objects = []
    sources = [SRC/'head.S', SRC/'main.c', SRC/'validate.c', payload]
    for src in sources:
        target=base/(src.stem+'.o')
        subprocess.run([llvm/'clang-23.exe',*flags,'-c',src,'-o',target],check=True)
        objects.append(target)
    elf=base/'shim.elf'
    subprocess.run([llvm/'ld.lld.exe','--gc-sections','--no-undefined','-T',SRC/'image.lds',*objects,
                    '-Map='+str(base/'shim.map'),'-o',elf],check=True)
    image=base/'Image'
    subprocess.run([llvm/'llvm-objcopy.exe','-O','binary',elf,image],check=True)
    kernel=image.read_bytes()
    if (len(kernel)%4096 or kernel[56:60]!=b'ARM\x64' or
        struct.unpack_from('<QQQ',kernel,8)!=(0,len(kernel),10) or len(kernel)>0xd000000):
        raise ValueError('bad Linux arm64 Image header')
    if not kernel.endswith(data):
        raise ValueError('Firmware payload differs from the compiled FD')
    header = bytearray(4096)
    struct.pack_into('<8s9I', header, 0, b'ANDROID!', len(kernel), 0, 0, 1584, 0, 0, 0, 0, 4)
    target = OUT / ('yupei-legacy-ram.img' if legacy else 'yupei-ram.img')
    target.write_bytes(header + kernel)
    print(target, hashlib.sha256(target.read_bytes()).hexdigest())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stock-boot', type=Path, default=ROOT/'private/backup/boot_a.img',
                        help='Read a local stock image to check its header layout')
    parser.add_argument('--legacy-bcd', action='store_true', help='Use the verified legacy BCD build')
    options = parser.parse_args()
    build(options.stock_boot, options.legacy_bcd)
