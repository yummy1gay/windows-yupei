"""Build upstream EDK II BaseTools with the VS Build Tools x86 developer shell."""
from pathlib import Path
import os
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
edk = root / 'external' / 'edk2'
bt = edk / 'BaseTools'
vs = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio'
vc = next(vs.glob('*/BuildTools/VC/Auxiliary/Build/vcvars32.bat'))
env = dict(os.environ, PYTHON_COMMAND=sys.executable, EDK_TOOLS_PATH=str(bt),
           BASE_TOOLS_PATH=str(bt), EDK_TOOLS_BIN=str(bt / 'Bin' / 'Win32'),
           WORKSPACE=str(edk), HOST_ARCH='IA32', VSLANG='1033', PYTHONIOENCODING='utf-8')
env['PATH'] = env['EDK_TOOLS_BIN'] + os.pathsep + env['PATH']
(root/'logs').mkdir(exist_ok=True)
with (root/'logs'/'build-basetools.log').open('wb') as log:
    subprocess.run(f'cmd.exe /d /c call "{vc}" && nmake -f Makefile c', cwd=bt, env=env,
                   stdout=log, stderr=subprocess.STDOUT, check=True)
print('BaseTools complete', [p.name for p in (bt/'Bin'/'Win32').glob('*.exe')])
