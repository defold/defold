#!/usr/bin/env python3
"""Package Google's bundletool with the pinned AAPT2 binaries from Google Maven."""

import argparse
import gzip
import hashlib
import io
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path


BUNDLETOOL_VERSION = '1.18.3'
BUNDLETOOL_SHA256 = 'a099cfa1543f55593bc2ed16a70a7c67fe54b1747bb7301f37fdfd6d91028e29'
AAPT2_VERSION = '9.5.3-16666295'
AAPT2_SHA256 = {
    'linux': 'fa1014cb1431622d292ef55ba870e75882ea19987bec541698b912f446a2d08f',
    'osx': 'a43df4c45549e8a877a8d61b130ee255669eec8a36064f2fc8cd58206457f2a3',
    'windows': '0cca28660dd8f8ac75c28023c14e929392e6d094ddac1564945d6ceca8fc6df8',
}
PACKAGE = Path(__file__).resolve().parents[2] / 'packages' / 'bundletool-all-common.tar.gz'


def read_artifact(url, expected_sha256, inputs):
    filename = url.rsplit('/', 1)[1]
    if inputs is None:
        print(f'Downloading {filename}')
        with urllib.request.urlopen(url, timeout=60) as response:
            data = response.read()
    else:
        data = (inputs / filename).read_bytes()
    if hashlib.sha256(data).hexdigest() != expected_sha256:
        raise ValueError(f'SHA-256 mismatch for {filename}')
    return io.BytesIO(data)


def package_bundletool(inputs, output):
    release = f'https://github.com/google/bundletool/releases/download/{BUNDLETOOL_VERSION}'
    upstream = read_artifact(f'{release}/bundletool-all-{BUNDLETOOL_VERSION}.jar', BUNDLETOOL_SHA256, inputs)
    maven = f'https://dl.google.com/dl/android/maven2/com/android/tools/build/aapt2/{AAPT2_VERSION}'
    replacements = {}
    for classifier, checksum in AAPT2_SHA256.items():
        artifact = read_artifact(f'{maven}/aapt2-{AAPT2_VERSION}-{classifier}.jar', checksum, inputs)
        platform = 'macos' if classifier == 'osx' else classifier
        binary = 'aapt2.exe' if classifier == 'windows' else 'aapt2'
        with zipfile.ZipFile(artifact) as aapt2:
            for name in (binary, 'NOTICE'):
                replacements[f'{platform}/{name}'] = aapt2.read(name)

    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        jar = Path(temp) / 'bundletool-all.jar'
        with zipfile.ZipFile(upstream) as source, zipfile.ZipFile(jar, 'w') as target:
            target.comment = source.comment
            for entry in source.infolist():
                data = replacements.pop(entry.filename, None)
                if data is None:
                    data = source.read(entry)
                target.writestr(entry, data)
            if replacements:
                raise ValueError(f'Missing entries in upstream bundletool: {sorted(replacements)}')

        # Use fixed archive metadata so the same inputs produce the same package.
        package = Path(temp) / 'package.tar.gz'
        with package.open('wb') as raw, gzip.GzipFile(filename='', fileobj=raw, mode='wb', compresslevel=9, mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode='w') as archive, jar.open('rb') as data:
                entry = tarfile.TarInfo('share/java/bundletool-all.jar')
                entry.size = jar.stat().st_size
                archive.addfile(entry, data)
        package.replace(output)
    print(f'Wrote {output} (bundletool {BUNDLETOOL_VERSION}, AAPT2 {AAPT2_VERSION})')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--inputs', type=Path, help='Read the four original release JARs from this directory offline')
    parser.add_argument('--output', type=Path, default=PACKAGE, help=f'Output archive (default: {PACKAGE.name})')
    args = parser.parse_args()
    package_bundletool(args.inputs, args.output)
