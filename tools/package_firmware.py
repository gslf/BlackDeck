"""Package an existing build for ESP Web Tools. Offsets come from ESP-IDF."""
import argparse
import json
from pathlib import Path
import re
import shutil
import zipfile

ROOT = Path(__file__).resolve().parents[1]
BOARDS = {
    'tdeck': ('.pio/build/tdeck', 'ESP32-S3', 'LilyGO T-Deck Plus', 9),
    'tab5': ('flavours/tab5/build', 'ESP32-P4', 'M5Stack Tab5', 18),
}
# PlatformIO renames the files after CMake generates flasher_args.json.
PIO_FILES = {'bootloader': 'bootloader.bin', 'partition-table': 'partitions.bin', 'app': 'firmware.bin'}


def package(flavour):
    directory, family, name, chip_id = BOARDS[flavour]
    build = ROOT / directory
    args = json.loads((build / 'flasher_args.json').read_text())
    if args['extra_esptool_args']['chip'] != family.lower().replace('-', ''):
        raise ValueError(f'Wrong target in {directory}')
    files = []
    end = 0
    for part, filename in PIO_FILES.items():
        spec = args[part]
        offset = int(spec['offset'], 0)
        source = build / (filename if flavour == 'tdeck' else spec['file'])
        size = source.stat().st_size
        if not size or offset < end or spec['encrypted'] not in (False, 'false'):
            raise ValueError(f'Invalid flash layout for {source}')
        if part != 'partition-table':
            with source.open('rb') as binary:
                header = binary.read(24)
            if len(header) != 24 or header[0] != 0xe9 or int.from_bytes(header[12:14], 'little') != chip_id:
                raise ValueError(f'Not a {family} image: {source}')
        end = offset + size
        files.append((source, {'path': filename, 'offset': offset}))
    version = re.search(r'^#define BD_VERSION "(.+)"', (ROOT / 'commons/core/bd.h').read_text(), re.M)[1]
    manifest = {
        'name': f'BlackDeck · {name}', 'version': version, 'size_kb': (size + 1023) // 1024,
        'new_install_prompt_erase': True,
        'builds': [{'chipFamily': family, 'parts': [part for _, part in files]}],
    }
    output = ROOT / 'website/firmware' / flavour
    output.mkdir(parents=True, exist_ok=True)
    with (ROOT / 'website/licenses.txt').open('w') as licenses:
        for label, path in [('BlackDeck', 'LICENSE'), ('Spleen', 'tools/fonts/LICENSE-spleen'),
                            ('CWtty', 'commons/modules/cw/cwtty/LICENSE')]:
            print(label, (ROOT / path).read_text(), sep='\n\n', file=licenses)
    for source, part in files:
        shutil.copyfile(source, output / part['path'])
    with zipfile.ZipFile(output / 'apps.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
        for path in sorted((ROOT / 'flavours' / flavour / 'app').glob('*/*.bda')):
            archive.write(path, 'apps/' + path.name)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + '\n')
    print(f'{name} {version} packaged in {output.relative_to(ROOT)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('flavour', choices=BOARDS)
    package(parser.parse_args().flavour)
