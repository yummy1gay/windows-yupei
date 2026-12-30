"""Build a RAM-only Yupei firmware using the pinned Mu-Silicium libraries on Windows."""
import argparse
import os
from pathlib import Path
import acpi
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
EXT = ROOT / 'external'
MU = EXT / 'Mu-Silicium'
CORE = MU / 'Mu_Basecore'
WORK = ROOT / 'out' / 'mu'
BT = EXT / 'edk2/BaseTools'


def install_text(p, value):
    if not p.exists() or p.read_text(encoding='utf-8') != value:
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(value, encoding='utf-8', newline='\n')


def fix_dependencies(folder):
    # Mu's dependency postprocessor sometimes leaves clang's absolute C
    # source as its own target. NMAKE rejects that as a circular rule.
    for path in folder.rglob('*.deps'):
        source = path.read_text(encoding='utf-8',errors='strict')
        target, separator, depends = source.partition(': ')
        if separator and depends.lstrip().startswith(target+' '):
            install_text(path, str(path.with_suffix('')) + separator + depends.replace('/', '\\'))


def configure():
    conf = WORK / 'Conf'
    conf.mkdir(exist_ok=True, parents=True)
    host = WORK / 'bin'
    host.mkdir(exist_ok=True)
    llvm = next(EXT.glob('llvm-mingw-*/bin'))
    iasl = next(EXT.glob('edk2-acpica-iasl/*/Windows-x86'))
    vsroot = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio'
    make = next(vsroot.glob('*/BuildTools/VC/Tools/MSVC/*/bin/Hostx64/x64'))
    for src, name in [(llvm/'clang-23.exe','clang.exe'),(llvm/'ld.lld.exe','lld-link.exe'),(llvm/'llvm-lib.exe','llvm-lib.exe')]:
        if not (host/name).exists():
            shutil.copyfile(src,host/name)
    for name in ('target','build_rule','tools_def'):
        s = (CORE / f'BaseTools/Conf/{name}.template').read_text(encoding='utf-8-sig')
        if name == 'tools_def':
            s = s.replace('ENV(CLANG_HOST_BIN)make', 'nmake.exe\n*_CLANGPDB_*_MAKE_FLAGS = /nologo')
        install_text(conf/(name+'.txt'),s)
    dirs = [ROOT / 'src', MU, CORE, MU/'Common/Mu', MU/'Common/Mu_OEM_Sample',
            MU/'Silicon/Qualcomm',MU/'Silicon/Silicium',MU/'Silicium-ACPI',MU/'Silicium-ACPI/Silicon/Qualcomm']
    bindirs = [host,llvm,make,iasl,BT/'Bin/Win32', Path(sys.executable).parent]
    env = dict(os.environ)
    env.update(WORKSPACE=str(WORK), CONF_PATH=str(conf), EDK_TOOLS_PATH=str(BT),
               BASE_TOOLS_PATH=str(BT), EDK_TOOLS_BIN=str(BT/'Bin/Win32'),
               PYTHON_COMMAND=sys.executable, PYTHONIOENCODING='utf-8', PYTHONUTF8='1',
               CLANG_BIN=str(host)+os.sep, CLANG_HOST_BIN=str(make)+os.sep,
               IASL_PREFIX=str(iasl)+os.sep, PACKAGES_PATH=os.pathsep.join(map(str,dirs)))
    env['PATH'] = os.pathsep.join(map(str,bindirs)) + os.pathsep + env['PATH']
    return env


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--jobs', type=int, default=3)
    parser.add_argument('--legacy-bcd', type=Path, metavar='DIR', help='Directory with original BCD and ESP files')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('Choose a positive job count')
    if args.legacy_bcd:
        from legacy_bcd import verify
        verify(args.legacy_bcd)
    acpi.generate()
    env = configure()
    project = 'YupeiLegacy' if args.legacy_bcd else 'Yupei'
    fix_dependencies(WORK/'Build'/project/'RELEASE_CLANGPDB/AARCH64')
    command = [str(Path(sys.executable).parent / 'edk2_build.exe'), '-p', 'YupeiPkg/Yupei.dsc',
               '-a','AARCH64','-b','RELEASE','-t','CLANGPDB','-n',str(args.jobs),
               '-D','FD_BASE=0xA7100000','-D','FD_SIZE=0x300000','-D','FD_BLOCKS=0x300',
               '-D','ENABLE_SECUREBOOT=0','-D','MEMORY_PROTECTION=TRUE','-D','SHIP_MODE=FALSE',
               '-D',f'YUPEI_LEGACY_BCD={int(args.legacy_bcd is not None)}','-D','BUILDID_STRING=Yupei','all']
    log = ROOT / 'logs/mu-build.log'
    log.parent.mkdir(exist_ok=True,parents=True)
    with log.open('wb') as stream:
        result = subprocess.run(command, env=env, cwd=WORK, stdout=stream, stderr=subprocess.STDOUT)
    print(log.read_text(encoding='utf-8',errors='replace')[-2400:])
    sys.exit(result.returncode)
