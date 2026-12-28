"""Tab5 native input, graphics, navigation, persistence and SD apps."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]
sim = repo / 'sim/build-tab5/blackdeck-sim'


def pixels(path):
    data = path.read_bytes()
    assert data[:2] == b'BM' and struct.unpack_from('<ii', data, 18) == (1280, 720)
    assert len(data) == 54 + 1280 * 720 * 3
    # Ignore the top and bottom bars (both font sizes).
    return data[54 + 32 * 3840:-32 * 3840]


def run(root, script):
    keys = root / 'keys.txt'
    keys.write_text('wait 300\n' + script + '\nend\n')
    subprocess.run([sim, '--root', root, '--script', keys], cwd=root, check=True, timeout=30)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    subprocess.run(['cc', '-std=c11', '-Icommons', '-Iflavours/tab5', '-Iflavours/tab5/main',
                    'sim/tests/tab5.c', 'flavours/tab5/main/hid.c', '-o', root / 'input'],
                   cwd=repo, check=True)
    subprocess.run([root / 'input'], check=True)
    print('HID and panel coordinates OK')
    (root / 'sd/apps').mkdir(parents=True)
    for path in (repo / 'flavours/tab5/app').glob('*/*.bda'):
        shutil.copy(path, root / 'sd/apps')
    run(root, """shot launcher.bmp
chord p
wait 1700
chord n
type n
type Tab5 note
shot note.bmp
key ok
shot menu.bmp
key esc
key esc
chord C
shot chess.bmp
chord O
shot map.bmp
type +
shot zoom.bmp
type w
shot world.bmp
chord S
key enter
shot display.bmp
key down 2
key right
shot large.bmp""")
    assert pixels(root / 'sd/shots/shot001.bmp') == pixels(root / 'launcher.bmp')
    assert next((root / 'int/notes').glob('*.txt')).read_text() == 'Tab5 note'
    assert pixels(root / 'map.bmp') == pixels(root / 'world.bmp')
    screens = ['launcher', 'note', 'menu', 'chess', 'map', 'zoom', 'display', 'large']
    assert len({pixels(root / (name + '.bmp')) for name in screens}) == len(screens)
    print('Native screenshots, menus, notes, chess, map and fonts OK')
    for app in ('dice', 'doodle', 'life', 'timer'):
        run(root, f"""shot home.bmp
type {app}
key enter
wait 500
shot running.bmp
chord q
wait 500
shot exit.bmp""")
        assert pixels(root / 'home.bmp') == pixels(root / 'exit.bmp') != pixels(root / 'running.bmp'), app
    print('SD apps OK')

    # Version 4 had two more reserved bytes and 15 shortcut slots.
    config = root / 'cfg.bin'
    run(root, 'chord u')
    saved = bytearray(config.read_bytes())
    assert struct.unpack_from('<HH', saved) == (0xBD01, 6)
    assert saved[16] == 1 and saved[29:33] == b'hfen'
    saved[2] = 4
    saved[16] = 0
    saved[29:47] = bytes(3) + saved[29:44]
    saved[33] = ord('x')  # custom FILES shortcut
    saved[47:56] = b'MyDevice\x00'
    config.write_bytes(saved)
    run(root, """shot migrated.bmp
chord X
shot shifted.bmp
chord x
shot files.bmp""")
    updated = config.read_bytes()
    assert updated[2] == 6 and updated[16] == 1
    assert updated[29:47] == saved[32:47] + b'rvw'
    assert updated[47:] == saved[47:]
    assert pixels(root / 'migrated.bmp') == pixels(root / 'shifted.bmp') != pixels(root / 'files.bmp')
    print('Keyboard orientation, settings migration and Ctrl shortcuts OK')

    # Upgrading from 0.5 keeps a custom W binding and manual orientation.
    old = bytearray(updated)
    old[2] = 5
    old[16] = 0
    old[29:47] = bytes(1) + updated[29:46]
    old[31] = ord('w')
    config.write_bytes(old)
    run(root, 'wait 100')
    new = config.read_bytes()
    assert new[2] == 6 and new[16] == 0
    assert new[29:47] == old[30:47] + bytes(1) and new[47:] == old[47:]
