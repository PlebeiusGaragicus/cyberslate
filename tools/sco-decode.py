#!/usr/bin/env python3
"""tools/sco-decode.py RAW [OUT.wav] [--wb] [--lsb|--msb] [--invert]: a /dev/rossini_sco capture → WAV (2026-11-28).

RAW is what read() gave: 32-byte packets, 30 bytes off the air + a u16 that is 1 when the chip marked the packet
valid (rossini/src/kmod/rossini_sco.c). Narrowband (the default) is CVSD, 64 kbit/s: decoded here with the
Bluetooth Core spec's CVSD (Vol 2 Part B §9.2: J=K=4, δmin 10, δmax 1280, β=1-1/1024, h=1-1/32), filtered and
taken down 8× to 8 kHz. The lowest bit of a byte is the first in time (the default; --msb reads the other way, for
comparing: until 2026-11-30 the order was chosen by "less energy above 2 kHz", which picked the wrong one, because
the wrong order smears the voice's own high band away: docs/review-2026-11-30-bt-audio.md).
--wb: wideband; the packets pair up into 60-byte eSCO frames (H2 header + 57 bytes of mSBC + 1 pad) and ffmpeg's
SBC decoder makes the 16 kHz WAV. Prints the packets, how many were valid, and the level.
"""
import math
import os
import struct
import subprocess
import sys
import tempfile
import wave


def packets(raw):
    for i in range(0, len(raw) - 31, 32):
        yield raw[i:i + 30], struct.unpack_from('<H', raw, i + 30)[0]


def cvsd_decode(data, lsb_first=True, invert=False):
    J, dmin, dmax = 4, 10.0, 1280.0
    beta, h = 1 - 1 / 1024, 1 - 1 / 32
    delta, xhat, hist = dmin, 0.0, 0
    out = []
    for byte in data:
        for k in range(8):
            bit = (byte >> k) & 1 if lsb_first else (byte >> (7 - k)) & 1
            if invert:
                bit ^= 1
            hist = ((hist << 1) | bit) & ((1 << J) - 1)
            if hist == 0 or hist == (1 << J) - 1:
                delta = min(delta + dmin, dmax)
            else:
                delta = max(beta * delta, dmin)
            y = xhat + (delta if bit else -delta)
            y = max(-32767.0, min(32767.0, y))
            out.append(y)
            xhat = h * y
    return out


def lowpass_decimate(x, factor=8, taps=63, cutoff=3400.0, rate=64000.0):
    # windowed-sinc FIR, then every factor-th sample
    fc = cutoff / rate
    m = taps // 2
    w = []
    for n in range(taps):
        t = n - m
        s = 2 * fc if t == 0 else math.sin(2 * math.pi * fc * t) / (math.pi * t)
        w.append(s * (0.54 - 0.46 * math.cos(2 * math.pi * n / (taps - 1))))
    g = sum(w)
    w = [v / g for v in w]
    out = []
    for i in range(m, len(x) - m, factor):
        acc = 0.0
        for j, c in enumerate(w):
            acc += c * x[i - m + j]
        out.append(acc)
    return out


def hiss(pcm, rate=8000):
    # share of energy in first differences: a stand-in for "above 2 kHz"
    if len(pcm) < 2:
        return 1.0
    e = sum(v * v for v in pcm) or 1.0
    d = sum((pcm[i] - pcm[i - 1]) ** 2 for i in range(1, len(pcm)))
    return d / e


def write_wav(path, pcm, rate):
    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b''.join(struct.pack('<h', int(max(-32767, min(32767, v)))) for v in pcm))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = {a for a in sys.argv[1:] if a.startswith('--')}
    if not args:
        print(__doc__)
        sys.exit(2)
    raw = open(args[0], 'rb').read()
    out = args[1] if len(args) > 1 else os.path.splitext(args[0])[0] + '.wav'
    pk = list(packets(raw))
    valid = sum(1 for _, v in pk if v)
    print(f'sco-decode: {len(pk)} packets ({len(pk) * 3.75 / 1000:.1f} s narrowband), {valid} valid')
    data = b''.join(p for p, _ in pk)
    if '--wb' in flags:
        frames = bytearray()
        for i in range(0, len(data) - 59, 60):
            f = data[i:i + 60]
            j = f.find(b'\xad')
            if j >= 0 and j + 57 <= len(f):
                frames += f[j:j + 57]
        with tempfile.NamedTemporaryFile(suffix='.sbc', delete=False) as t:
            t.write(frames)
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'sbc', '-i', t.name, '-ar', '16000', out], check=True)
        os.unlink(t.name)
        print(f'sco-decode: {len(frames) // 57} mSBC frames → {out}')
        return
    orders = [False] if '--msb' in flags else [True]
    best = None
    for lsb in orders:
        pcm = lowpass_decimate(cvsd_decode(data, lsb, '--invert' in flags))
        score = hiss(pcm)
        print(f'sco-decode: {"LSB" if lsb else "MSB"} first: hiss {score:.3f}')
        if best is None or score < best[0]:
            best = (score, lsb, pcm)
    _, lsb, pcm = best
    peak = max((abs(v) for v in pcm), default=0)
    rms = math.sqrt(sum(v * v for v in pcm) / max(1, len(pcm)))
    write_wav(out, pcm, 8000)
    print(f'sco-decode: {"LSB" if lsb else "MSB"} first → {out}: {len(pcm) / 8000:.1f} s, peak {peak:.0f}, rms {rms:.0f}')


main()
