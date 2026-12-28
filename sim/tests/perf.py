"""Reproducible UI workloads. CPU is host process time, not device latency."""
import argparse
from pathlib import Path
import statistics
import subprocess
import os
import tempfile

repo = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--bin', type=Path, default=repo/'sim/build-tab5/blackdeck-sim')
parser.add_argument('--runs', type=int, default=5)
parser.add_argument('--check', action='store_true', help='check work budgets for the current Tab5 simulator')
args = parser.parse_args()
jobs = {
    'home': 'key down\nkey up\n' * 15,
    'setup': 'chord s\nwait 300\nperf reset\n' + 'key down\nkey up\n' * 15,
    'notes': 'chord n\ntype n\nwait 300\nperf reset\n' + 'type a\n' * 30,
    'touch': 'chord n\ntype n\ntouch 736 28\nwait 300\nperf reset\n' + 'touch 137 140\n'*30,
    'paddles': 'chord w\ntype 4\nwait 300\nperf reset\n' +
               ('touch 180 632\nwait 140\ntouch 1110 632\nwait 280\n') * 8,
    'send': 'chord w\ntype 2\nwait 300\nperf reset\n' + ('type j\nwait 180\ntype k\nwait 380\n') * 6,
    'send_touch': 'chord w\ntype 2\nwait 300\nperf reset\n' +
                  ('touch 180 632\nwait 180\ntouch 1110 632\nwait 380\n') * 6,
    'idle': 'chord w\ntype 4\nwait 300\nperf reset\nwait 5000\n',
}
print('scene blits output_px dirty_px fill_area host_cpu_ms')
for name, steps in jobs.items():
    samples = []
    for _ in range(args.runs):
        with tempfile.TemporaryDirectory() as d:
            script = Path(d)/'script'
            script.write_text('wait 300\nperf reset\n'+steps+'wait 100\nperf '+name+'\nend\n')
            env = dict(os.environ)
            if name in ('touch', 'paddles', 'send_touch'):
                env['BD_NO_KEYBOARD'] = '1'
            else:
                env.pop('BD_NO_KEYBOARD', None)
            log = subprocess.check_output([args.bin.resolve(), '--root', d, '--script',script],
                                          env=env, text=True, timeout=15)
            row, = [l for l in log.splitlines() if l.startswith('PERF '+name+' ')]
            samples.append([float(x) for x in row.split()[2:]])
    median = [statistics.median(c) for c in zip(*samples)]
    print(name, *median)
    if args.check:
        # Keep margins for clock changes and randomized lessons. No host speed limits.
        _, output, dirty, fill, _ = median
        if name in ('paddles', 'send', 'send_touch'):
            assert 0 < output < 300000, (name, median)
        if name in ('notes', 'touch'):
            assert 0 < dirty < 1000000 and fill < 1500000, (name, median)
        if name in ('home', 'setup'):
            assert 0 < dirty < 4000000, (name, median)
        if name == 'idle':
            assert output < 50000, (name, median)
