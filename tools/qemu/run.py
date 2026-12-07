#!/usr/bin/env python3
"""Run the BlackDeck `qemu` build in Espressif's QEMU and drive it with a key script.

usage: tools/qemu/run.py SCRIPT [--out DIR] [--storage DIR] [--keep-flash FILE]

The script uses the simulator's commands (type / key / chord / hold / wait / shot / end)
plus `stat` (print stack and heap numbers) and `expect TEXT` (fail unless TEXT has
appeared on the console). Screenshots are read from the firmware's framebuffer
through the emulator's GDB stub. Exit status is non-zero on any panic, reboot,
stack overflow, heap corruption or failed `expect`.
"""
import argparse, glob, os, re, socket, struct, subprocess, sys, threading, time, zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HOME = os.path.expanduser("~")
BUILD = os.path.join(ROOT, ".pio", "build", "qemu")
IDF = os.path.join(HOME, ".platformio", "packages", "framework-espidf")
ESPTOOL = os.path.join(HOME, ".platformio", "packages", "tool-esptool", "esptool")
GDB = os.path.join(HOME, ".platformio", "packages", "tool-xtensa-esp-elf-gdb", "bin", "xtensa-esp32s3-elf-gdb")
KEYS = {"enter": b"\r", "esc": b"\x1b", "bksp": b"\x08", "tab": b"\t", "up": b"\x11", "down": b"\x12",
        "left": b"\x13", "right": b"\x14", "ok": b"\x15", "space": b" "}
BAD = [b"Guru Meditation", b"abort() was called", b"Backtrace:", b"stack overflow", b"CORRUPT HEAP",
       b"Stack smashing", b"assert failed", b"Rebooting...", b"LoadProhibited", b"StoreProhibited"]


def find_qemu():
    c = sorted(glob.glob(os.path.join(HOME, ".espressif", "tools", "qemu-xtensa", "*", "qemu", "bin", "qemu-system-xtensa")))
    if not c:
        sys.exit("QEMU not found: python3 $IDF_PATH/tools/idf_tools.py install qemu-xtensa")
    return c[-1]


def png(path, raw, w=320, h=240, scale=2):
    rows = bytearray()
    for y in range(h):
        line = bytearray()
        for x in range(w):
            v = raw[(y * w + x) * 2] | raw[(y * w + x) * 2 + 1] << 8
            r, g, b = (v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31
            line += bytes((r, g, b)) * scale
        rows += (b"\0" + line) * scale

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w * scale, h * scale, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))


class Run:
    def __init__(self, a):
        self.a, self.log, self.lock = a, bytearray(), threading.Lock()
        self.fail = []
        os.makedirs(a.out, exist_ok=True)
        self.flash = a.keep_flash or os.path.join(a.out, "flash.bin")
        if not (a.keep_flash and os.path.exists(a.keep_flash)):
            self.make_flash()
        self.sport, self.gport = 5555 + os.getpid() % 500, 6100 + os.getpid() % 500
        self.q = subprocess.Popen(
            [find_qemu(), "-M", "esp32s3", "-m", "8M", "-display", "none", "-monitor", "none", "-no-reboot",
             "-drive", "file=%s,if=mtd,format=raw" % self.flash,
             "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true",
             "-serial", "tcp:127.0.0.1:%d,server=on,wait=on" % self.sport, "-gdb", "tcp:127.0.0.1:%d" % self.gport],
            stdin=subprocess.DEVNULL)
        for _ in range(50):
            try:
                self.s = socket.create_connection(("127.0.0.1", self.sport)); break
            except OSError:
                time.sleep(0.1)
        else:
            sys.exit("cannot reach the emulator's serial port")
        threading.Thread(target=self.reader, daemon=True).start()

    def make_flash(self):
        parts = ["0x0", os.path.join(BUILD, "bootloader.bin"), "0x8000", os.path.join(BUILD, "partitions.bin"),
                 "0x10000", os.path.join(BUILD, "firmware.bin")]
        if self.a.storage:
            img = os.path.join(self.a.out, "storage.img")
            # ESP-IDF's image generator needs the `construct` module: let uv supply it
            subprocess.check_call(["uv", "run", "--no-project", "--with", "construct", "python",
                                   os.path.join(IDF, "components", "fatfs", "wl_fatfsgen.py"),
                                   self.a.storage, "--partition_size", str(0xBF0000), "--sector_size", "4096",
                                   "--long_name_support", "--output_file", img], stdout=subprocess.DEVNULL)
            parts += ["0x410000", img]
        subprocess.check_call([ESPTOOL, "--chip", "esp32s3", "merge-bin", "-o", self.flash, "--pad-to-size", "16MB",
                               "--flash-mode", "dio"] + parts, stdout=subprocess.DEVNULL)

    def reader(self):
        with open(os.path.join(self.a.out, "uart.log"), "wb") as f:
            while True:
                try:
                    d = self.s.recv(4096)
                except OSError:
                    return
                if not d:
                    return
                f.write(d); f.flush()
                with self.lock:
                    self.log += d

    def text(self):
        with self.lock:
            return bytes(self.log)

    def send(self, b, gap=0.12):
        for i in range(len(b)):
            self.s.sendall(b[i:i + 1])
            time.sleep(gap)

    def stat(self, quiet=False):
        n = self.text().count(b"#STAT")
        self.s.sendall(b"\x1d")
        for _ in range(100):
            time.sleep(0.1)
            t = self.text()
            if t.count(b"#STAT") > n and t.rstrip().endswith(b"ms=" + t.rsplit(b"ms=", 1)[-1].strip()) and t.endswith(b"\n"):
                line = t[t.rindex(b"#STAT"):].split(b"\n")[0].decode()
                if not quiet:
                    print("   ", line)
                return line
        return None

    def shot(self, path):
        raw = os.path.join(self.a.out, "fb.raw")
        cmd = "target remote :%d\ndump binary memory %s gfx_fb ((char*)gfx_fb)+153600\ndetach\n" % (self.gport, raw)
        with open(os.path.join(self.a.out, "gdb.cmd"), "w") as f:
            f.write("set pagination off\nset confirm off\n" + cmd)
        subprocess.run([GDB, "-batch", "-x", os.path.join(self.a.out, "gdb.cmd"), os.path.join(BUILD, "firmware.elf")],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
        with open(raw, "rb") as f:
            png(path, f.read())

    def check(self):
        t = self.text()
        for b in BAD:
            if b in t and b.decode() not in self.fail:
                self.fail.append(b.decode())
        if t.count(b"rst:0x") > 1 and "reboot" not in self.fail:
            self.fail.append("reboot")
        if self.q.poll() is not None and "emulator exited" not in self.fail:
            self.fail.append("emulator exited")
        return not self.fail

    def run(self):
        t0 = time.time()
        while time.time() - t0 < 90:                # wait for the input loop to answer
            if self.stat(quiet=True) or not self.check():
                break
        else:
            self.fail.append("firmware never reached its input loop")
        print("boot: %.1fs" % (time.time() - t0))
        for ln in open(self.a.script, encoding="utf-8"):
            ln = ln.rstrip("\n")
            if not ln.strip() or ln.startswith("#") or not self.check():
                continue
            c, _, arg = ln.partition(" ")
            if c == "type":
                self.send(arg.encode("latin-1", "replace"), 0.06)
            elif c == "key":
                p = arg.split()
                self.send(KEYS[p[0]] * (int(p[1]) if len(p) > 1 else 1))
            elif c == "chord":
                self.send(b"\x16" + (b" " if arg == "space" else arg.encode()[:1]), 0.1); time.sleep(0.45)
            elif c == "hold":
                self.s.sendall(b"\x17"); time.sleep(1.0)
            elif c == "wait":
                time.sleep(int(arg) / 1000)
            elif c == "raw":                        # raw HEX: send bytes as they are
                self.s.sendall(bytes.fromhex(arg))
            elif c == "stat":
                self.stat()
            elif c == "expect":
                time.sleep(0.3)
                if arg.encode() not in self.text():
                    self.fail.append("expected on console: " + arg)
            elif c == "shot":
                time.sleep(0.5)
                out = os.path.join(self.a.out, os.path.basename(arg).rsplit(".", 1)[0] + ".png")
                self.shot(out); print("    shot", os.path.relpath(out))
            elif c == "fuzz":                       # fuzz COUNT SEED: random keys everywhere
                import random
                n, seed = (int(x) for x in arg.split())
                rnd = random.Random(seed)
                pool = [b"\r"] * 6 + [b"\x1b"] * 4 + [b"\x11", b"\x12", b"\x13", b"\x14"] * 4 + [b"\x15", b"\x08", b" "] * 2 + \
                       [bytes([x]) for x in range(0x21, 0x7f)]
                for i in range(n):
                    k = rnd.choice(pool)
                    if rnd.random() < 0.04:
                        k = b"\x16" + k               # chord
                    self.s.sendall(k)
                    time.sleep(0.03 if len(k) == 1 else 0.4)
                    if i % 250 == 249 and (not self.check() or not self.stat()):
                        self.fail.append("stopped during fuzz at key %d" % i); break
            elif c == "end":
                break
            time.sleep(0.15)
        last = self.stat()
        if not last:
            self.fail.append("firmware stopped answering")
        self.check()
        self.q.kill()
        if self.fail:
            print("FAIL:", "; ".join(self.fail))
            print(self.text()[-1500:].decode("latin-1"))
            return 1
        print("PASS")
        return 0


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("script")
    ap.add_argument("--out", default=os.path.join(ROOT, "tools", "qemu", "out"))
    ap.add_argument("--storage", help="directory to pre-load as the internal FAT partition (/int)")
    ap.add_argument("--keep-flash", help="reuse this flash image across runs (tests persistence)")
    sys.exit(Run(ap.parse_args()).run())
