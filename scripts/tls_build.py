"""Build the freestanding TLS library and Mozilla trust store into the image."""

import hashlib
from pathlib import Path
import re
import ssl
import subprocess
import tarfile
from urllib.request import urlopen


def dependency(folder, url, digest):
    path = folder / url.rsplit('/', 1)[1]
    if path.exists():
        data = path.read_bytes()
    else:
        with urlopen(url, timeout=45) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f'Unexpected SHA-256 for {path.name}')
    if not path.exists():
        path.write_bytes(data)
    return path


def sources(folder):
    folder.mkdir(parents=True, exist_ok=True)
    archive = dependency(folder, 'https://www.bearssl.org/bearssl-0.6.tar.gz',
                         '6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14')
    files = []
    with tarfile.open(archive) as package:
        for item in package:
            if not item.isfile():
                continue
            name = Path(item.name).relative_to('bearssl-0.6')
            if name.parts[0] not in ('inc', 'src') and name.name != 'LICENSE.txt':
                continue
            dest = folder / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(package.extractfile(item).read())
            if name.suffix == '.c':
                files.append(name)
    return files


def trust_store(folder):
    # curl's Mozilla CA extract (MPL 2.0). BearSSL decodes the DER in the OS.
    pem = dependency(folder, 'https://curl.se/ca/cacert-2026-12-03.pem',
                     'e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12')
    certs = re.findall(r'-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----',
                       pem.read_text(encoding='utf-8'), re.S)
    if not certs:
        raise ValueError('Empty TLS trust store')
    bundle = bytearray()
    for cert in certs:
        der = ssl.PEM_cert_to_DER_cert(cert)
        bundle.extend(len(der).to_bytes(2, 'little'))
        bundle.extend(der)
    (folder / 'roots.bin').write_bytes(bundle)
    (folder / 'roots.h').write_text(f'#define ROOT_COUNT {len(certs)}\n', encoding='ascii')
    subprocess.run(['i686-elf-objcopy', '-I', 'binary', '-O', 'elf32-i386', '-B', 'i386',
                    '--rename-section', '.data=.rodata,alloc,load,readonly,data,contents',
                    'roots.bin', 'roots.o'], cwd=folder, check=True)


def build_tls(root, out):
    folder = out / 'tls'
    folder.mkdir(exist_ok=True)
    archive = folder / 'libbearssl.a'
    header = root / 'kernel/lib/string.h'
    if (not archive.exists() or not (folder / 'inc/bearssl.h').exists() or
            archive.stat().st_mtime < max(Path(__file__).stat().st_mtime, header.stat().st_mtime)):
        files = sources(folder)
        # Do not use OS entropy/time APIs or SSE registers not saved by the kernel.
        flags = ['-m32', '-Os', '-std=c99', '-ffreestanding', '-fno-pie', '-fno-stack-protector',
                 '-fno-strict-aliasing', '-fno-asynchronous-unwind-tables', '-DBR_i386=0',
                 '-Isrc', '-Iinc', '-I', header.parent]
        subprocess.run(['i686-elf-gcc', *flags, '-c', *files], cwd=folder, check=True)
        objects = [src.with_suffix('.o').name for src in files]
        subprocess.run(['i686-elf-ar', 'rcs', 'new.a', *objects], cwd=folder, check=True)
        (folder / 'new.a').replace(archive)
    trust_store(folder)
    return [folder / 'roots.o', archive]
