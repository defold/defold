"""Check 16 KB PT_LOAD and GNU_RELRO alignment in Android ELF files, APKs and AABs."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


PAGE_SIZE = 16384


def check_program_headers(output):
    errors = []
    load_count = 0
    writable_loads = []
    relro_segments = []
    for line in output.splitlines():
        fields = line.split()
        if not fields or fields[0] not in ('LOAD', 'GNU_RELRO'):
            continue
        try:
            if len(fields) < 8:
                raise ValueError('incomplete program header')
            offset, address, memory_size, alignment = (
                int(fields[index], 16) for index in (1, 2, 5, -1))
        except ValueError:
            errors.append('Cannot parse program header: ' + line.strip())
            continue

        if fields[0] == 'LOAD':
            load_count += 1
            if memory_size and 'W' in ''.join(fields[6:-1]):
                writable_loads.append((address, address + memory_size))
            if alignment < PAGE_SIZE or alignment & (alignment - 1):
                errors.append('PT_LOAD alignment 0x%x must be a power of two >= 0x4000: %s'
                              % (alignment, line.strip()))
            if (address - offset) % PAGE_SIZE:
                errors.append('PT_LOAD virtual address and file offset differ modulo 0x4000: '
                              + line.strip())
        else:
            relro_segments.append((address, address + memory_size, line.strip()))

    for start, end, header in relro_segments:
        if end % PAGE_SIZE == 0:
            continue
        # Rounding RELRO up is safe if it ends with its LOAD and no writable data shares the tail.
        page_end = end + PAGE_SIZE - end % PAGE_SIZE
        ends_with_load = any(load_start <= start and load_end == end
                             for load_start, load_end in writable_loads)
        writable_tail = any(load_start < page_end and end < load_end
                            for load_start, load_end in writable_loads)
        if not ends_with_load or writable_tail:
            errors.append('GNU_RELRO end 0x%x must be 16 KB aligned or end its PT_LOAD '
                          'with no writable data in the rest of the page: %s' % (end, header))

    if not load_count:
        errors.append('No PT_LOAD program headers found')
    return errors


def check_elf(readelf, path):
    try:
        result = subprocess.run([readelf, '--program-headers', '--wide', str(path)],
                                check=True, capture_output=True, text=True)
        return check_program_headers(result.stdout)
    except subprocess.CalledProcessError as error:
        return ['readelf failed: ' + error.stderr.strip()]
    except OSError as error:
        return [str(error)]


def check_artifact(readelf, path):
    suffix = Path(path).suffix.lower()
    if suffix not in ('.apk', '.aab'):
        yield path, check_elf(readelf, path)
        return

    # APKs store libraries at the root. Each AAB module has its own lib directory.
    found = False
    try:
        with zipfile.ZipFile(path) as archive, tempfile.TemporaryDirectory() as directory:
            library = Path(directory) / 'library.so'
            for entry in archive.infolist():
                parts = entry.filename.split('/')
                if suffix == '.aab':
                    parts = parts[1:]
                if (len(parts) != 3 or parts[0] != 'lib' or
                        parts[1] not in ('arm64-v8a', 'x86_64') or not parts[2].endswith('.so')):
                    continue
                found = True
                with archive.open(entry) as src, library.open('wb') as dst:
                    shutil.copyfileobj(src, dst)
                yield f'{path}!/{entry.filename}', check_elf(readelf, library)
        if not found:
            yield path, ['No 64-bit Android libraries found']
    except (OSError, zipfile.BadZipFile) as error:
        yield path, [str(error)]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--readelf', required=True, help='Path to the NDK llvm-readelf')
    parser.add_argument('files', nargs='+', help='64-bit Android ELF files or packages containing 64-bit libraries')
    args = parser.parse_args(argv)
    failed = False
    for path in args.files:
        for name, errors in check_artifact(args.readelf, path):
            if errors:
                failed = True
                for error in errors:
                    print('%s: %s' % (name, error), file=sys.stderr)
            else:
                print('%s: 16 KB ELF alignment OK' % name)
    if failed:
        print('See https://developer.android.com/guide/practices/page-sizes#elf-alignment',
              file=sys.stderr)
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
