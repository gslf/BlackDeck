"""Run after building both simulators. Exercise CWtty audio and BlackDeck navigation."""
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[2]


def run(root, board, script, fixture):
    path = root / 'keys.txt'
    path.write_text('wait 300\n' + script + '\nend\n')
    sim = repo / 'sim' / ('build-tab5' if board == 'tab5' else 'build') / 'blackdeck-sim'
    subprocess.run([sim, '--root', root, '--script', path], check=True, timeout=30,
                   cwd=root, env={**os.environ, 'BD_MIC_PCM': str(fixture)})


def check(root, board, fixture):
    shortcut = 'w' if board == 'tab5' else 'W'
    (root / 'sd').mkdir(parents=True)
    run(root, board, f"""chord {shortcut}
shot menu.bmp
type 7
shot table.bmp
key enter
wait 1700
key esc
shot returned.bmp
type 1
wait 1800
type xxxx
wait 1100
key esc
type 2
shot prompt.bmp
type h
shot hint.bmp
type h
type j
wait 700
key esc
type 3
wait 17500
type s
key esc
type 4
type c
type j
wait 500
type k
wait 500
down space
wait 150
up space
wait 500
type s
key esc
type 5
type t
type t
key esc
type 9
key right
key esc
key esc""", fixture)
    shots = [(root / f'{name}.bmp').read_bytes() for name in ('menu','table','returned','prompt','hint')]
    assert len(set(shots)) == len(shots)
    logs = sorted(p.read_text().strip() for p in (root / 'sd/cw').glob('CW-*.txt'))
    assert logs == ['CQ CQ DE IU1ABC 73', 'E T T'], logs
    folder = root / 'int/cw'
    scores = (folder / 'practice.txt').read_text()
    assert 'copy_failed=1\n' in scores and 'send_answers=1\n' in scores, scores
    assert (folder / 'settings.txt').read_text().splitlines()[0] == '1'
    run(root, board, 'type cw\nkey enter\ntype 8\ntype e\nkey esc', fixture)
    exported, = (root / 'sd/cw').glob('STATS-*.txt')
    assert exported.read_text() == scores
    print(board, 'CW modes, transcript, settings and score persistence OK')


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    binary, fixture = work / 'cw', work / 'test.pcm'
    cw = repo / 'commons/modules/cw'
    subprocess.run(['cc', '-std=c11', '-O2', '-Icommons', 'sim/tests/cw.c', cw / 'cw_audio.c',
                    *sorted((cw / 'cwtty').glob('*.c')), '-lm', '-o', binary], check=True, cwd=repo)
    subprocess.run([binary, fixture], check=True)
    for name in ('tab5', 'tdeck'):
        check(work / name, name, fixture)
        if os.environ.get('CW_SCREENSHOTS'):
            prefix = 'tab5-' if name == 'tab5' else ''
            home = 'tab5' if name == 'tab5' else 'launcher'
            folder = work / ('shots-' + name)
            folder.mkdir()
            run(folder, name, f"""shot {home}.bmp
type cw
key enter
shot {prefix}cw.bmp
type 3
wait 13500
shot {prefix}cw-rx.bmp
key esc""", fixture)
            for bmp in folder.glob('*.bmp'):
                subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', bmp, '-vf',
                                'scale=max(640\\,iw):-1:flags=neighbor',
                                repo / 'website/shots' / (bmp.stem + '.png')], check=True)
