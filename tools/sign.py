"""Create test-signed development packages. No certificate store or BCD changes."""
import datetime as dt
import hashlib
import json
from pathlib import Path
import secrets
import shutil
import subprocess
import tempfile
import zipfile

from cryptography import x509
from cryptography.hazmat.primitives import hashes,serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.hazmat.primitives.serialization import pkcs12
from cryptography.x509.oid import NameOID,ExtendedKeyUsageOID
from wdk import EXT,ROOT,SDK,OUT,VERS

TOOLROOT=EXT/'microsoft.windows.wdk.x64/c'
INF=TOOLROOT/'tools'/VERS/'x64/infverif.exe'
CAT=TOOLROOT/'bin'/VERS/'x86/Inf2Cat.exe'
SIGN=SDK/'bin'/VERS/'x64/signtool.exe'
PACKAGE=EXT/'microsoft.windows.wdk.x64.10.0.26100.6584.nupkg'
PIN='c393d03dfb640b5c92f546b32f6770ef68cd3aaf691956e7d66d8e2c28a1b55e'


def verify_wdk():
    # Pin the complete NuGet archive whose Microsoft author signature and
    # repository countersignature were checked by nuget verify -All.
    with PACKAGE.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest()!=PIN:
            raise ValueError('Different WDK package')
    with zipfile.ZipFile(PACKAGE) as z:
        found=set()
        for n in z.namelist():
            path=Path(n)
            if '..' in path.parts or path.is_absolute(): raise ValueError(n)
            f=TOOLROOT.parent/path
            if f.parent not in (CAT.parent,INF.parent) or path.suffix.lower() not in ('.exe','.dll','.xml'):
                continue
            data=z.read(n)
            if not f.exists():
                f.parent.mkdir(parents=True,exist_ok=True)
                f.write_bytes(data)
            if f.read_bytes()!=data: raise ValueError('Modified tool '+str(f))
            found.add(f)
        if not {CAT,INF}<=found:
            raise ValueError('Missing tools')
    if not SIGN.is_file(): raise FileNotFoundError(SIGN)


def run(args,log):
    p=subprocess.run(args,cwd=log.parent,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    if p.returncode:
        print(p.stdout.decode('utf-8','replace')[-1100:])
        raise RuntimeError(f'{Path(args[0]).name} failed ({p.returncode})')
    with log.open('ab') as f:
        f.write(p.stdout)


def sign(names, destination):
    trust_scope = 'Self-signed ARM64 development packages'
    verify_wdk()
    destination.mkdir(parents=True,exist_ok=True)
    private=ROOT/'private'
    private.mkdir(exist_ok=True)
    now=dt.datetime.now(dt.timezone.utc)
    key=rsa.generate_private_key(public_exponent=65537,key_size=3072)
    dn=x509.Name([x509.NameAttribute(NameOID.COMMON_NAME,'Yupei - ARM64 development')])
    cert=(x509.CertificateBuilder().subject_name(dn).issuer_name(dn).public_key(key.public_key())
          .serial_number(x509.random_serial_number()).not_valid_before(now-dt.timedelta(days=2))
          .not_valid_after(now+dt.timedelta(days=180))
          .add_extension(x509.BasicConstraints(ca=False,path_length=None),critical=True)
          .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.CODE_SIGNING]),critical=False)
          .add_extension(x509.KeyUsage(True,False,False,False,False,False,False,False,False),critical=True)
          .sign(key,hashes.SHA256()))
    (destination/'yupei.cer').write_bytes(cert.public_bytes(serialization.Encoding.DER))
    result={'trust':trust_scope,'cert_sha256':cert.fingerprint(hashes.SHA256()).hex(),
            'expires':cert.not_valid_after_utc.isoformat(),'packages':{}}
    with tempfile.TemporaryDirectory(dir=private,prefix='throwaway-key-') as tmp:
        pfx=Path(tmp)/'yupei.pfx'
        pw=secrets.token_urlsafe(27)
        enc=serialization.PrivateFormat.PKCS12.encryption_builder().kdf_rounds(20000).build(pw.encode())
        pfx.write_bytes(pkcs12.serialize_key_and_certificates(b'yupei',key,cert,None,enc))
        signer=[SIGN,'sign','/q','/fd','SHA256','/f',pfx,'/p',pw]
        for name in names:
            src=OUT/name
            package=destination/name
            package.mkdir(exist_ok=True)
            log=destination/(name+'.log')
            log.write_bytes(b'')
            for suffix in ['.inf','.sys']:
                shutil.copyfile(src/(name+suffix),package/(name+suffix))
            inf,sys,cat=[package/(name+ext) for ext in ('.inf','.sys','.cat')]
            if cat.exists():
                cat.unlink()
            run([INF,'/w',inf],log)
            run([*signer,'/ph',sys],log)
            run([CAT,'/driver:'+str(package),'/os:10_GE_ARM64','/uselocaltime'],log)
            run([*signer,cat],log)
            if sys.read_bytes()==(src/sys.name).read_bytes() or not cat.stat().st_size:
                raise ValueError(name)
            result['packages'][name]={p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in (inf,sys,cat)}
            print(name,'InfVerif /w, embedded signature and Arm64 catalog OK',flush=True)
    (destination/'manifest.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print('Disposable key removed. Host trust and boot configuration unchanged.')
