"""Record raw radio snapshots from an AI Passport running ESP-SDR. Receive only.
Usage: python sdr_capture.py --port COM5 --out captures
Writes survey.bin, cells.bin (packed 10-bit I/-Q, as sent) and index.json. Needs pyserial."""
import argparse, json, os, time, zlib
import serial
N = 16380
SIZE = (N * 20 + 7) // 8

def exact(p, n):
    d = bytearray()
    while len(d) < n:
        c = p.read(n - len(d))
        if not c: raise TimeoutError(f"short read {len(d)}/{n}")
        d += c
    return bytes(d)

def cmd(p, s):
    p.write((s + "\n").encode()); return p.readline().decode("ascii", "replace").strip()

def sync(p):
    end = time.monotonic() + 15; p.timeout = .2
    while time.monotonic() < end:
        m = f"SYNC {time.monotonic_ns()}".encode()
        p.write(b"\nRELEASE\n" + m + b"\n")
        t = time.monotonic() + 1
        while time.monotonic() < t:
            if p.readline().strip() == m:
                p.timeout = 5; return
    raise TimeoutError("no reply from ESP-SDR on this port")

def capture(p):
    h = cmd(p, f"CAP20 {N} 6").split()
    if len(h) != 4 or h[0] != "DATA" or int(h[1]) != N: raise RuntimeError(" ".join(h) or "no reply")
    d = exact(p, SIZE)
    if zlib.crc32(d) != int(h[2], 16): raise RuntimeError("bad checksum")
    return d, int(h[3])

def record(p, f, where, freq, gain, count, index, errors):
    for s in (f"FREQ {freq}", gain):
        r = cmd(p, s)
        if not r.startswith("OK"): errors.append([freq, s, r]); return
    for _ in range(count):
        try: d, us = capture(p)
        except (RuntimeError, TimeoutError) as e:
            errors.append([freq, gain, str(e)]); sync(p); continue
        index.append({"file": where, "at": f.tell(), "mhz": freq, "gain": gain, "us": us,
                      "gain_reply": cmd(p, "GAIN?") if gain == "GAIN HARDWARE" and _ == 0 else None})
        f.write(d)

def main():
    a = argparse.ArgumentParser(); a.add_argument("--port", required=True); a.add_argument("--out", default="captures")
    a.add_argument("--quick", action="store_true", help="a few frequencies only"); a = a.parse_args()
    os.makedirs(a.out, exist_ok=True)
    p = serial.Serial(a.port, 115200, timeout=5)
    sync(p)
    info = {c: cmd(p, c) for c in ("INFO", "CAPS", "VERSION?", "RANGE?", "LIMITS?", "GAIN?", "TRANSPORT?")}
    print(json.dumps(info, indent=1))
    top = json.loads(info["LIMITS?"].split(" ", 1)[1])["gain"][1]
    info["CAPPHASE RANDOM"] = cmd(p, "CAPPHASE RANDOM")
    index, errors, t0 = [], [], time.time()
    fixed = f"GAIN MANUAL {round(top * .75)}"
    survey = [1842, 2140, 2437, 2660] if a.quick else list(range(1800, 2771, 10))
    cells = [2140] if a.quick else [*range(1830, 1881, 10), *range(2115, 2170, 10), *range(2625, 2690, 10)]
    with open(os.path.join(a.out, "survey.bin"), "wb") as f:
        for m in survey:
            record(p, f, "survey", m, fixed, 3, index, errors)
        print("survey done", len(index), "captures,", len(errors), "errors", flush=True)
    with open(os.path.join(a.out, "cells.bin"), "wb") as f:
        for m in cells:
            record(p, f, "cells", m, "GAIN HARDWARE", 5 if a.quick else 40, index, errors)
            print("cells", m, "MHz,", len(errors), "errors so far", flush=True)
    cmd(p, "GAIN HARDWARE"); cmd(p, "RELEASE"); p.close()
    with open(os.path.join(a.out, "index.json"), "w") as f:
        json.dump({"info": info, "samples": N, "bytes": SIZE, "rate": 16e6, "captures": index, "errors": errors}, f)
    print(f"{len(index)} captures, {len(errors)} errors, {time.time() - t0:.0f} s"); print(errors[:10])
main()
