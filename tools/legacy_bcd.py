"""Verify the original one-CPU ESP before enabling the volatile eight-CPU override."""
import io
import zlib

from dissect.regf.regf import RegistryHive


def processor_count(data):
    hive = RegistryHive(io.BytesIO(data))
    for obj in hive.open("Objects").subkeys():
        for key in obj.subkeys():
            if key.name.lower() != 'elements':
                continue
            values = {item.name: item for item in key.subkeys()}
            if '12000002' not in values or '25000061' not in values:
                continue
            if not values['12000002'].value('Element').value.lower().endswith('winload.efi'):
                continue
            value = values['25000061'].value('Element')
            if value.cell.Data + 4096 + 4 == 0x372c and len(value.value) == 8:
                return int.from_bytes(value.value, 'little')
    raise ValueError('Original winload.efi numproc element missing')


def verify(directory):
    bcd = bytearray((directory / 'BCD-1cpu-ux').read_bytes())
    if processor_count(bcd) != 1:
        raise ValueError('Expected the original one-CPU BCD')
    with (directory / 'win_esp-1cpu-ux.img').open('rb') as esp:
        esp.seek((14925889 - 14917632) * 4096)
        page = esp.read(4096)
    if page != bcd[0x3000:0x4000] or zlib.crc32(page) != 0xb0666c11:
        raise ValueError('The ESP page differs from the original BCD')
    bcd[0x372c] = 8
    if processor_count(bcd) != 8:
        raise ValueError('Volatile numproc override failed validation')
    print('Original ESP verified for the eight-CPU override', flush=True)
