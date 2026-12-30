"""Use the official WDK ARM64 kit with clang-cl and MS Link. No signing or installation."""
from pathlib import Path
import os
import subprocess
import hashlib
import json

import pefile

ROOT=Path(__file__).resolve().parents[1]
EXT=ROOT/'external'
OUT=ROOT/'out/drivers'
LLVM=next(EXT.glob('llvm-mingw-*/bin'))
CLANG=LLVM/'clang-23.exe'
WDK=EXT/'microsoft.windows.wdk.arm64/c'
VERS='10.0.26100.0'
SDK=Path(os.environ['ProgramFiles(x86)'])/'Windows Kits/10'
VC=next((Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio').glob('*/BuildTools/VC/Tools/MSVC/*'))
UKE=EXT/'uke-woa/drivers'
UKE_PIN='cb99120712972bd9bf387f4e9e4ce29d3ceb105d'


def verify_uke():
    if subprocess.check_output(['git','-C',UKE,'rev-parse','HEAD']).decode().strip()!=UKE_PIN:
        raise ValueError('Check the UKE baseline revision')
    if subprocess.check_output(['git','-C',UKE,'status','--porcelain','--untracked-files=no','--','.']).strip():
        raise ValueError('Local edits in UKE source. Inspect before copying')


def step(argv,work,log):
    log.parent.mkdir(exist_ok=True,parents=True)
    env=os.environ.copy()
    env['PATH']=str(LLVM)+os.pathsep+env['PATH']
    with log.open('wb') as stream:
        cmd=[str(x) for x in argv]
        stream.write((subprocess.list2cmdline(cmd)+'\n').encode())
        stream.flush()
        r=subprocess.run(cmd,cwd=work,env=env,stdout=stream,stderr=subprocess.STDOUT)
    if r.returncode:
        lines=log.read_text(encoding='utf-8',errors='replace').splitlines()[1:]
        print('\n'.join(x[:240] for x in (list(filter(lambda x:'error' in x.lower(),lines)) or lines)[0:12]))
        raise RuntimeError(f'Command failed, see {log}')


def kmdf(name,sources,extra_libs=(),includes=(),defs=()):
    return kernel_driver(name,sources,extra_libs,includes,defs,True)


def wdm(name,sources,extra_libs=(),includes=(),defs=()):
    return kernel_driver(name,sources,extra_libs,includes,defs,False)


def kernel_driver(name,sources,extra_libs=(),includes=(),defs=(),framework=True):
    work=OUT/name
    work.mkdir(parents=True,exist_ok=True)
    lib=WDK/'Lib'/VERS/'km/arm64'
    wdf=WDK/'Lib/wdf/kmdf/arm64/1.33'
    paths=[*includes,VC/'include',WDK/'Include'/VERS/'km',WDK/'Include/wdf/kmdf/1.33',
           SDK/'Include'/VERS/'shared',SDK/'Include'/VERS/'ucrt']
    for p in paths+[lib,wdf]:
        if not p.is_dir(): raise FileNotFoundError(p)
    flags=['--driver-mode=cl','--target=aarch64-pc-windows-msvc','/nologo','/TC','/W3','/O2','/GS','/guard:cf','/Zl',
           '/Zp8','/Gy','/c','/X','/clang:-ffreestanding','/clang:-fno-builtin',
           '/clang:-Wno-pragma-pack','/clang:-Wno-ignored-attributes','/clang:-Wno-unknown-pragmas',
           '/clang:-Wno-microsoft-anon-tag','/clang:-Wno-microsoft-enum-value','/clang:-Wno-invalid-token-paste',
           '/clang:-Wno-incompatible-pointer-types-discards-qualifiers']
    macros=['_ARM64_','ARM64','_KERNEL_MODE=1','KMDF_VERSION_MAJOR=1','KMDF_VERSION_MINOR=33',
            'KMDF_MINIMUM_VERSION_REQUIRED=33','NTDDI_VERSION=0x0A00000C','_WIN32_WINNT=0x0A00',
            'UNICODE','_UNICODE','WDF_TYPE_DEFAULT_SECTION_NAME=".rdata"',*defs]
    objects=[]
    for src in sources:
        ob=work/(src.stem+'.obj')
        step([CLANG,*flags,*['/D'+s for s in macros],*['/I'+str(f) for f in paths],
              '/Fo'+str(ob),src],work,work/(src.stem+'.log'))
        objects.append(ob)
    sysfile=work/(name+'.sys')
    libraries=['BufferOverflowFastFailK.lib',*(['WdfDriverEntry.lib','WdfLdr.lib'] if framework else []),*extra_libs,
               'libcntpr.lib','ntoskrnl.lib','hal.lib','wdmsec.lib']
    # The MS linker applies the WDK nonpageable defaults and resolves the
    # WDF stub .drectve records for the ARM64 kernel ABI.
    step([VC/'bin/Hostx64/x64/link.exe','/nologo','/machine:arm64','/driver','/subsystem:native,10.00',
          '/kernel','/section:INIT,d','/guard:cf','/map:'+str(work/(name+'.map')),
          '/entry:'+('FxDriverEntry' if framework else 'GsDriverEntry'),'/nodefaultlib','/incremental:no','/integritycheck','/dynamicbase','/nxcompat',
          '/opt:ref','/opt:icf','/release','/out:'+str(sysfile),'/libpath:'+str(lib),'/libpath:'+str(wdf),
          *objects,*libraries],work,work/'link.log')
    with pefile.PE(str(sysfile)) as pe:
        if (pe.FILE_HEADER.Machine!=0xaa64 or pe.OPTIONAL_HEADER.Subsystem!=1 or
                not pe.OPTIONAL_HEADER.DllCharacteristics & 0x4000 or
                any(not s.Characteristics&0x08000000 for s in pe.sections
                    if s.Name.rstrip(b'\0') in (b'.text',b'.rdata',b'.data',b'.pdata')) or
                any(s.Characteristics&0xa0000000==0xa0000000 for s in pe.sections)):
            raise RuntimeError('Invalid native ARM64 image or RWX section')
        report={'name':name,'sha256':hashlib.sha256(sysfile.read_bytes()).hexdigest(),
                'machine':'ARM64','subsystem':'Native','tested_on_board':False,'signed':False,
                'imports':sorted(record.dll.decode('ascii') for record in pe.DIRECTORY_ENTRY_IMPORT)}
        (work/'report.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
        print(report,flush=True)
    return sysfile
