"""Headless v0.4 regressions. Run after make -C sim, optionally passing a simulator path."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[2]
sim = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else repo / 'sim/build/blackdeck-sim'


def run(root, script):
    keys = root / 'keys.txt'
    keys.write_text('wait 300\n' + script + '\nend\n')
    subprocess.run([sim, '--root', root, '--script', keys], cwd=root, check=True, timeout=30)


def pixels(root, name, first=0, last=240):
    # The simulator writes uncompressed 24-bit BMPs, bottom row first.
    return (root / name).read_bytes()[54 + (240 - last) * 960:54 + (240 - first) * 960]


def test_mesh(root):
    run(root, """type mesh
key enter
type s
key right
key down
key right
key down 3
key enter
shot node.bmp
chord q
shot cancelled.bmp
key down 4
key enter
key down
key enter
type OnlyMT
key enter
key enter
chord q
chord q
mesh demo
key enter
chord q
wait 1500
shot mt.bmp
type s
key right
key down 7
key enter
key down
key enter
type Test
key enter
shot open.bmp
key enter
chord q
wait 1500
shot mc.bmp
type s
key left
chord q
wait 1500
shot mt-again.bmp
type s
key right
chord q
wait 1500
shot mc-again.bmp""")
    mesh = root / 'int/mesh'
    cfg = (mesh / 'mesh.cfg').read_bytes()
    assert b'OnlyMT\0' in cfg and b'#test\0' in cfg
    assert bytes.fromhex('9cd8fcf22a47333b591d96a2b848b73f') in cfg
    assert (mesh / 'mt.nodes').stat().st_size and not (mesh / 'mc.nodes').exists()
    assert (mesh / 'mt.log').stat().st_size and not (mesh / 'mc.log').exists()
    # Ignore the status banner. Channel rows, previews and direct chats follow the network.
    assert pixels(root, 'mt.bmp', 48, 180) != pixels(root, 'mc.bmp', 48, 180)
    assert pixels(root, 'mc.bmp', 48, 180) == pixels(root, 'mc-again.bmp', 48, 180)
    assert pixels(root, 'mt.bmp', 48, 180) == pixels(root, 'mt-again.bmp', 48, 180)


def test_input(root):
    run(root, """type map
key enter
shot world.bmp
finger 32 40
pinch 60
pinch 105
shot spread.bmp
pinch 60
finger 32 40
pinch 0
shot close.bmp
type +
shot zoom.bmp
chord E
shot edit.bmp
modhold 90
shot menu.bmp
chord q
shot back.bmp
chord N
modhold 90
shot notes.bmp
key enter
type Hello
modhold 90
shot editor-menu.bmp
chord q
chord q
shot saved.bmp
chord G
type 3
key enter
shot start.bmp
down d
wait 180
up d
shot right.bmp
wait 400
shot stopped.bmp
down a
wait 100
up a
shot left.bmp
wait 300
shot released.bmp
chord q
type 4
key enter
key down 2
key enter
shot mines.bmp
type p
shot pause.bmp
type p
shot resumed.bmp""")
    assert pixels(root, 'world.bmp', 12) == pixels(root, 'close.bmp', 12)
    assert pixels(root, 'spread.bmp', 12) == pixels(root, 'zoom.bmp', 12) != pixels(root, 'world.bmp', 12)
    assert pixels(root, 'edit.bmp', 12) == pixels(root, 'back.bmp', 12) != pixels(root, 'menu.bmp', 12)
    assert next((root / 'int/notes').glob('*.txt')).read_text() == 'Hello'
    assert pixels(root, 'start.bmp') != pixels(root, 'right.bmp') == pixels(root, 'stopped.bmp')
    assert pixels(root, 'right.bmp') != pixels(root, 'left.bmp') == pixels(root, 'released.bmp')
    assert pixels(root, 'mines.bmp', 228) == pixels(root, 'pause.bmp', 228) == pixels(root, 'resumed.bmp', 228)
    assert len(set(pixels(root, 'mines.bmp', 228))) > 1


def test_apps(root):
    (root / 'sd/apps').mkdir(parents=True)
    for path in (repo / 'flavours/tdeck/app').glob('*/*.bda'):
        shutil.copy(path, root / 'sd/apps')
    for app in ('dice', 'timer', 'doodle', 'spiro'):
        run(root, f"""shot launcher.bmp
type {app}
key enter
wait 1300
shot {app}.bmp
type q
wait 500
shot plain.bmp
chord q
wait 500
shot exit.bmp""")
        assert pixels(root, 'plain.bmp', 12, 208) != pixels(root, 'launcher.bmp', 12, 208)
        assert pixels(root, 'exit.bmp', 12, 208) == pixels(root, 'launcher.bmp', 12, 208)


for test in (test_mesh, test_input, test_apps):
    with tempfile.TemporaryDirectory() as tmp:
        test(Path(tmp))
    print(test.__name__, 'OK')
