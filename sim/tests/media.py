"""Run after building both flavours. Uses the scripted audio and camera sources."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import wave

repo = Path(__file__).resolve().parents[2]


def run(root, sim, script, **env):
    keys = root / 'media.txt'
    keys.write_text('wait 300\n' + script + '\nend\n')
    subprocess.run([sim, '--root', root, '--script', keys], cwd=root,
                   env={**os.environ, **env}, check=True, timeout=30)


def check_voice(root, sim, shortcut):
    speaker = root / 'speaker.pcm'
    run(root, sim, f"""chord {shortcut}
type t
type r
wait 1100
shot recording.bmp
key enter
shot saved.bmp
key enter
wait 200
shot playing.bmp
wait 1600
shot stopped.bmp""", BD_SPEAKER_PCM=str(speaker))
    path, = (root / 'sd/voice').glob('*.wav')
    with wave.open(str(path)) as f:
        assert (f.getframerate(), f.getnchannels(), f.getsampwidth()) == (16000, 1, 2)
        assert f.getnframes() >= 16000
        samples = struct.unpack(f'<{f.getnframes()}h', f.readframes(f.getnframes()))
    raw = speaker.read_bytes()
    output = struct.unpack(f'<{len(raw)//2}h', raw)
    # The 600 ms speaker test and the saved WAV both go through the output HAL.
    assert max(output[:9600]) == 6000 and min(output[:9600]) == -6000
    assert min(samples) < 0 < max(samples)
    assert output[9600:] == tuple(int(x / 2) for x in samples)  # default volume 5/10
    saved = (root / 'saved.bmp').read_bytes()[54:-1280*32*3]
    assert saved == (root / 'stopped.bmp').read_bytes()[54:-1280*32*3]
    assert saved != (root / 'playing.bmp').read_bytes()[54:-1280*32*3]


def check_silence(root, sim, shortcut):
    quiet = root / 'quiet'
    (quiet / 'sd').mkdir(parents=True)
    source = quiet / 'silent.pcm'
    source.write_bytes(bytes(64000))
    run(quiet, sim, f"""chord {shortcut}
type r
wait 1100
shot recording.bmp
key enter
wait 1800
key enter
wait 200
shot playing.bmp
wait 1600""", BD_MIC_PCM=str(source), BD_SPEAKER_PCM=str(quiet / 'out.pcm'))
    wav, = (quiet / 'sd/voice').glob('*.wav')
    with wave.open(str(wav)) as f:
        pcm = f.readframes(f.getnframes())
    assert len(pcm) >= 32000 and not any(pcm) and pcm == (quiet / 'out.pcm').read_bytes()
    for shot in ('recording.bmp', 'playing.bmp'):
        def meter(folder):
            frame = (folder / shot).read_bytes()
            width, height = struct.unpack_from('<ii', frame, 18)
            return frame[54 + width * 3 * (height // 5):54 + width * 3 * (height // 2)]
        assert meter(root) != meter(quiet)


def check_camera(root, sim):
    run(root, sim, """chord v
wait 250
key enter
type v
wait 1000
key esc""")
    jpg, = (root / 'sd/DCIM').glob('*.jpg')
    assert jpg.read_bytes().startswith(b'\xff\xd8')
    avi, = (root / 'sd/DCIM').glob('*.avi')
    data = avi.read_bytes()
    assert data[:4] == b'RIFF' and data[8:12] == b'AVI ' and data[220:224] == b'movi'
    assert struct.unpack_from('<I', data, 4)[0] == len(data) - 8
    assert struct.unpack_from('<II', data, 64) == (1280, 720)
    frames = struct.unpack_from('<I', data, 48)[0]
    assert frames >= 5
    offset = 224
    for _ in range(frames):
        assert data[offset:offset+4] == b'00dc'
        size = struct.unpack_from('<I', data, offset+4)[0]
        offset += 8
        assert data[offset:offset+2] == b'\xff\xd8' and data[offset+size-2:offset+size] == b'\xff\xd9'
        offset += size + (size & 1)
    assert offset == len(data)


def check_usb(root, sim):
    run(root, sim, """shot launcher.bmp
chord s
key down 7
key enter
key down 2
key enter
wait 350
shot usb.bmp
wait 3000
shot home.bmp
chord p
wait 200""", BD_CHARGING='1', BD_USB_MSC='1', BD_USB_EJECT_MS='1500')
    def body(name):
        return (root / name).read_bytes()[54 + 24*3840:-24*3840]
    assert body('launcher.bmp') == body('home.bmp') != body('usb.bmp')
    assert (root / 'sd/shots/shot001.bmp').is_file()


with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / 'mic'
    subprocess.run(['cc', '-std=c11', '-Icommons', '-Isim/tests/mock', 'sim/tests/microphone.c',
                    'commons/hal/esp/microphone.c', '-o', test], cwd=repo, check=True)
    subprocess.run([test], check=True)
    print('ES7210 TDM routing, stuck input, reopen and Tab5 stereo OK')

for board in ('tdeck', 'tab5'):
    sim = repo / 'sim' / ('build-tab5' if board == 'tab5' else 'build') / 'blackdeck-sim'
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / 'sd').mkdir()
        shortcut = 'r' if board == 'tab5' else 'R'
        check_voice(root, sim, shortcut)
        check_silence(root, sim, shortcut)
        if os.getenv('VOICE_SCREENSHOTS'):
            dest = 'tab5-voice.png' if board == 'tab5' else 'voice.png'
            subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', root / 'recording.bmp',
                            '-vf', 'scale=max(640\\,iw):-1:flags=neighbor',
                            repo / 'website/shots' / dest], check=True)
        if board == 'tab5':
            check_camera(root, sim)
            check_usb(root, sim)
    print(board, 'media OK')
