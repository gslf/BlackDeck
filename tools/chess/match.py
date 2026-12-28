#!/usr/bin/env python3
"""Strength tests for the BlackDeck chess engine.

  gcc -O2 -I. -Icommons -Iflavours/tdeck -o /tmp/bd-uci tools/chess/uci.c commons/modules/chess/chess_board.c \\
      commons/modules/chess/chess_movegen.c commons/modules/chess/chess_search.c \\
      commons/modules/chess/chess_game.c commons/modules/chess/chess_notation.c
  tools/chess/match.py --uci /tmp/bd-uci bd:10 sf:1800 --games 40      one match
  tools/chess/match.py --uci /tmp/bd-uci --calibrate                    all ten levels

Players: `bd:LEVEL[:NPS]` is BlackDeck at a level, thinking on a virtual clock that
runs at NPS nodes per second (default 70000, the estimate for the ESP32-S3 at
240 MHz); `sf:ELO` is the installed Stockfish with UCI_LimitStrength.
Elo figures are a maximum-likelihood fit with the Stockfish players pinned to
their nominal rating.
"""
import argparse, math, subprocess, sys, threading
from concurrent.futures import ThreadPoolExecutor

OPENINGS = [l.split() for l in """
e2e4 e7e5 g1f3 b8c6 f1b5 a7a6
e2e4 e7e5 g1f3 b8c6 f1c4 f8c5
e2e4 e7e5 g1f3 g8f6 f3e5 d7d6
e2e4 c7c5 g1f3 d7d6 d2d4 c5d4
e2e4 c7c5 g1f3 b8c6 d2d4 c5d4
e2e4 c7c5 b1c3 b8c6 g2g3 g7g6
e2e4 e7e6 d2d4 d7d5 b1c3 g8f6
e2e4 e7e6 d2d4 d7d5 e4e5 c7c5
e2e4 c7c6 d2d4 d7d5 b1c3 d5e4
e2e4 d7d5 e4d5 d8d5 b1c3 d5a5
e2e4 g7g6 d2d4 f8g7 b1c3 d7d6
e2e4 g8f6 e4e5 f6d5 d2d4 d7d6
d2d4 d7d5 c2c4 e7e6 b1c3 g8f6
d2d4 d7d5 c2c4 c7c6 g1f3 g8f6
d2d4 d7d5 c2c4 d5c4 g1f3 g8f6
d2d4 g8f6 c2c4 g7g6 b1c3 f8g7
d2d4 g8f6 c2c4 e7e6 b1c3 f8b4
d2d4 g8f6 c2c4 e7e6 g1f3 b7b6
d2d4 g8f6 c2c4 c7c5 d4d5 e7e6
d2d4 f7f5 g2g3 g8f6 f1g2 e7e6
d2d4 d7d5 g1f3 g8f6 c1f4 e7e6
c2c4 e7e5 b1c3 g8f6 g1f3 b8c6
c2c4 g8f6 b1c3 e7e6 e2e4 d7d5
g1f3 d7d5 g2g3 g8f6 f1g2 c7c6
g1f3 g8f6 c2c4 g7g6 b1c3 f8g7
e2e4 e7e5 f2f4 e5f4 g1f3 g7g5
e2e4 e7e5 b1c3 g8f6 f2f4 d7d5
e2e4 e7e5 d2d4 e5d4 d1d4 b8c6
b2b3 e7e5 c1b2 b8c6 e2e3 d7d5
f2f4 d7d5 g1f3 g8f6 e2e3 g7g6
""".strip().split("\n")]


class Engine:
    def __init__(self, spec, uci, sf_ms):
        self.spec = spec
        kind, *rest = spec.split(":")
        self.go = "go"
        if kind == "bd":
            self.p = self.spawn([uci])
            self.cmd("nps %s" % (rest[1] if len(rest) > 1 else "70000"))
            self.cmd("level %s" % rest[0])
        else:
            self.p = self.spawn(["stockfish"])
            self.cmd("uci"); self.until("uciok")
            for o, v in (("Threads", 1), ("Hash", 16), ("UCI_LimitStrength", "true"), ("UCI_Elo", rest[0])):
                self.cmd("setoption name %s value %s" % (o, v))
            self.go = "go movetime %d" % sf_ms
        self.cmd("isready"); self.until("readyok")

    @staticmethod
    def spawn(argv):
        return subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1)

    def cmd(self, s):
        self.p.stdin.write(s + "\n"); self.p.stdin.flush()

    def until(self, word):
        while True:
            l = self.p.stdout.readline()
            if not l:
                raise RuntimeError("%s died" % self.spec)
            if l.startswith(word):
                return l.strip()

    def move(self, moves):
        self.cmd("position startpos moves " + " ".join(moves))
        self.cmd(self.go)
        return self.until("bestmove").split()[1]

    def status(self, moves):
        self.cmd("position startpos moves " + " ".join(moves))
        self.cmd("status")
        return int(self.until("status").split()[1])

    def close(self):
        try:
            self.cmd("quit"); self.p.wait(timeout=2)
        except Exception:
            self.p.kill()


def play(white, black, opening, a):
    """1 / 0.5 / 0 from white's point of view."""
    w, b, ref = Engine(white, a.uci, a.sf_ms), Engine(black, a.uci, a.sf_ms), Engine("bd:1", a.uci, a.sf_ms)
    try:
        for e in (w, b):
            e.cmd("ucinewgame")
        moves = list(opening)
        while len(moves) < 400:
            st = ref.status(moves)
            if st == 1:                              # checkmate: the side to move lost
                return 0.0 if len(moves) % 2 == 0 else 1.0
            if st != 0:
                return 0.5
            m = (w if len(moves) % 2 == 0 else b).move(moves)
            if m in ("0000", "(none)"):
                return 0.5
            moves.append(m)
        return 0.5
    finally:
        for e in (w, b, ref):
            e.close()


def match(x, y, games, a, pool):
    """score of x against y over `games` games, colours alternating"""
    jobs = []
    for g in range(games):
        op = OPENINGS[(g // 2) % len(OPENINGS)]
        jobs.append((g % 2, pool.submit(play, x, y, op, a) if g % 2 == 0 else pool.submit(play, y, x, op, a)))
    w = d = l = 0
    for flip, j in jobs:
        r = j.result()
        r = 1 - r if flip else r
        w += r == 1; d += r == 0.5; l += r == 0
    return w, d, l


def fit(results, fixed):
    """Elo by maximum likelihood; results = [(x, y, score_x, games)], fixed = {name: elo}."""
    names = sorted({n for r in results for n in r[:2]} - set(fixed))
    elo = dict(fixed, **{n: 1500.0 for n in names})
    for _ in range(4000):
        for n in names:
            got = exp = 0.0
            for x, y, s, g in results:
                if n not in (x, y):
                    continue
                o = y if n == x else x
                got += s if n == x else g - s
                exp += g / (1 + 10 ** ((elo[o] - elo[n]) / 400))
            tot = sum(g for x, y, s, g in results if n in (x, y))
            got = min(max(got, 0.25), tot - 0.25)     # keep 100% / 0% scores finite
            elo[n] += 40 * (got - exp) / tot * 4
    return elo


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("players", nargs="*")
    ap.add_argument("--uci", required=True, help="binary built from tools/chess/uci.c")
    ap.add_argument("--games", type=int, default=40)
    ap.add_argument("--sf-ms", type=int, default=300, help="Stockfish thinking time per move")
    ap.add_argument("--jobs", type=int, default=12)
    ap.add_argument("--nps", default="70000")
    ap.add_argument("--calibrate", action="store_true")
    a = ap.parse_args()
    with ThreadPoolExecutor(a.jobs) as pool:
        if not a.calibrate:
            x, y = a.players
            w, d, l = match(x, y, a.games, a, pool)
            print("%s vs %s: +%d =%d -%d  (%.1f%%)" % (x, y, w, d, l, 100 * (w + d / 2) / a.games))
            return
        lv = lambda n: "bd:%d:%s" % (n, a.nps)
        pairs = [(lv(n), lv(n + 1)) for n in range(1, 10)] + [(lv(n), lv(n + 2)) for n in range(1, 9)]
        anchors = {1: (1320, 1450), 2: (1320, 1500), 3: (1400, 1600), 4: (1500, 1700), 5: (1600, 1800), 6: (1700, 1900),
                   7: (1800, 2000), 8: (1900, 2100), 9: (1900, 2100, 2300), 10: (1900, 2100, 2300)}
        pairs += [(lv(n), "sf:%d" % e) for n, es in anchors.items() for e in es]
        results = []
        for x, y in pairs:
            w, d, l = match(x, y, a.games, a, pool)
            results.append((x, y, w + d / 2, a.games))
            print("%-14s %-14s +%-3d =%-3d -%-3d" % (x, y, w, d, l), flush=True)
        fixed = {n: float(n.split(":")[1]) for r in results for n in r[:2] if n.startswith("sf:")}
        elo = fit(results, fixed)
        print()
        for n in range(1, 11):
            print("level %2d  %4.0f" % (n, elo[lv(n)]))


if __name__ == "__main__":
    sys.exit(main())
