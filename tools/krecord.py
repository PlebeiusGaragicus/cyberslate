#!/usr/bin/env python3
"""
tools/krecord.py HOST OUTDIR [--for S] — record the Kindle's screen as it is used: a frame each time the screen
changes, with the time it appeared, stitched into a video that plays at the speed it happened.
Recording is Kindle-only (an 8-bit framebuffer, BusyBox's usleep); --stitch, which make-tour.py, make-sting.py and
vibe-replay.py use, works on any frames.

The Kindle reads its framebuffer over and over (~15 a second, while nothing changes) and sends a frame when it differs
from the last one sent and has held for one read (a screen half drawn isn't kept). Nothing is stored on the Kindle:
frames come over the SSH session as they're found (gzip -1, ~90 KB). Ends after S seconds (default 300), at Ctrl-C, or
when /tmp/krecord-stop exists on the Kindle (`tools/kssh HOST touch /tmp/krecord-stop`).

OUTDIR gets: NNNNNN.png (milliseconds since the recording began), frames.tsv (ms, file), and reel.mp4 (each frame
shown until the next; the last one 2 s). A real Kindle shows the user's own data: record only what's meant to be seen.
Needs Pillow (the scratchpad's venv) and ffmpeg.
  python3 -I tools/krecord.py cyberslate.local /tmp/rec --for 120       (then use the Kindle)
  python3 -I tools/krecord.py --stitch /tmp/rec [--max-hold S]       (reel.mp4 again; no frame held over S s: waits cut)
"""
import gzip, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The Kindle's side (BusyBox ash). A line "F <centiseconds of uptime> <bytes>" then that many bytes of gzip.
LOOP = r'''
rm -f /tmp/krecord-stop /tmp/krecord-cur
end=$(( $(cut -d. -f1 /proc/uptime) + DUR ))
prev=; last=; tprev=0
while [ ! -e /tmp/krecord-stop ] && [ "$(cut -d. -f1 /proc/uptime)" -lt "$end" ]; do
  t=$(cut -d' ' -f1 /proc/uptime | tr -d .)
  dd if=/dev/fb0 bs=STRIDE count=ROWS 2>/dev/null > /tmp/krecord-cur
  m=$(md5sum < /tmp/krecord-cur | cut -c1-32)
  if [ "$m" = "$prev" ] && [ "$m" != "$last" ]; then
    gzip -1 -c /tmp/krecord-cur > /tmp/krecord-cur.gz
    echo "F $tprev $(wc -c < /tmp/krecord-cur.gz)"; cat /tmp/krecord-cur.gz
    last=$m
  fi
  [ "$m" != "$prev" ] && tprev=$t
  prev=$m
  usleep 20000   # (room for the app: the Kindle has two slow cores)
done
rm -f /tmp/krecord-cur /tmp/krecord-cur.gz /tmp/krecord-stop
'''


def stitch(out, max_hold=None):
    rows = [l.split("\t") for l in open(f"{out}/frames.tsv").read().split("\n")[1:] if l]
    if not rows: sys.exit("krecord: no frames")
    with open(f"{out}/concat.txt", "w") as f:
        for k, (ms, name) in enumerate(rows):
            dur = (int(rows[k + 1][0]) - int(ms)) / 1000 if k + 1 < len(rows) else 2.0
            if max_hold: dur = min(dur, max_hold)
            f.write(f"file '{name}'\nduration {max(dur, 0.04):.3f}\n")
        f.write(f"file '{rows[-1][1]}'\n")   # (the concat demuxer drops the last duration without it)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "concat", "-safe", "0", "-i", f"{out}/concat.txt",
                    "-vf", "format=yuv420p", "-r", "30", "-c:v", "libx264", "-crf", "20", f"{out}/reel.mp4"], check=True)
    os.remove(f"{out}/concat.txt")
    print(f"{out}/reel.mp4: {len(rows)} frames")


def record(host, out, dur):
    from PIL import Image
    ssh = lambda c, **k: subprocess.run([f"{ROOT}/tools/kssh", host, c], capture_output=True, timeout=60, **k)
    geo = ssh("cat /sys/class/graphics/fb0/virtual_size /sys/class/graphics/fb0/stride").stdout.decode().split()
    W, stride = int(geo[0].split(",")[0]), int(geo[1])
    H = round(W * 1448 / 1072)
    os.makedirs(out, exist_ok=True)
    loop = LOOP.replace("DUR", str(int(dur))).replace("STRIDE", str(stride)).replace("ROWS", str(H))
    p = subprocess.Popen([f"{ROOT}/tools/kssh", host, loop], stdout=subprocess.PIPE)
    t0, rows = None, []
    print(f"krecord: recording {host} for up to {dur:.0f} s (stop: Ctrl-C, or touch /tmp/krecord-stop there)", flush=True)
    try:
        while True:
            head = p.stdout.readline()
            if not head: break
            _, cs, n = head.decode().split()
            raw = gzip.decompress(p.stdout.read(int(n)))
            t0 = int(cs) if t0 is None else t0
            ms = (int(cs) - t0) * 10
            name = f"{ms:06d}.png"
            Image.frombytes("L", (stride, H), raw[:stride * H]).crop((0, 0, W, H)).save(f"{out}/{name}")
            rows.append((ms, name))
            print(f"  {ms / 1000:7.2f} s  {name}", flush=True)
    except KeyboardInterrupt:
        ssh("touch /tmp/krecord-stop")
        p.wait(timeout=10)
    with open(f"{out}/frames.tsv", "w") as f:
        f.write("ms\tfile\n" + "".join(f"{ms}\t{name}\n" for ms, name in rows))
    stitch(out)


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["--stitch"] and len(a) in (2, 4): stitch(a[1], float(a[3]) if len(a) == 4 else None); sys.exit()
    if len(a) not in (2, 4) or (len(a) == 4 and a[2] != "--for"): sys.exit(__doc__)
    record(a[0], a[1], float(a[3]) if len(a) == 4 else 300)
