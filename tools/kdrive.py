#!/usr/bin/env python3
"""
tools/kdrive.py HOST ACTION… — drive the CyberSlate on a Kindle over SSH and take its screen: to check a thing on the
hardware. NOT for the guide: a real Kindle shows the user's own data (the guide's pictures are tools/guide.py's, on the
Mac, from invented data; demo mode, which this was written for, was removed 2026-11-15). Actions, one after another:
  tap X Y            a tap at design units (758 × 1024, as the code's coordinates)
  hold X Y [S]       a press held S seconds (default 1)
  swipe X Y X2 Y2    a drag, lifted at the end
  type TEXT          words typed as a keyboard would (the app's input line "type WORD", spaces between). The on-screen
                     keyboard's own keys are words too: `type enter` is its Enter (a form goes to its next field,
                     as tools/drive.py's key() does it). In a text of several words those words (enter, space, delete,
                     up, down, end …) go a letter a line and arrive as words (2026-12-03; until then "I can delete
                     one" arrived as "I can  one", and "up" moved the cursor).
                     A long text: several calls of ~100 characters (2026-12-01: a call with a key and 100 words
                     ended "Connection closed by remote host" with nothing typed; why wasn't found)
  key NAME           a hardware key (enter, backspace, left, right, pageup, pagedown …): NOT the keyboard's Enter
                     (2026-12-01: Vibe code's New app stayed in its name field after `key enter`)
  launch APP         launch.sh APP (an app, or a deep link `rossini has` accepts)
  wait S             S seconds
  shot OUT.png       the framebuffer (8-bit grey; the visible half) as a PNG
Touches go into the running app's input FIFO (/tmp/rossini-input.PID), stamped with /proc/uptime in centiseconds as the
input process stamps them. Needs Pillow for shot (the scratchpad's venv). Usage:
  python3 -I tools/kdrive.py cyberslate.local launch chat wait 2 tap 380 900 type "Hello there" shot /tmp/x.png
"""
import base64, os, struct, subprocess, sys, time, zlib
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host, args = sys.argv[1], sys.argv[2:]
def ssh(cmd, inp=None):
    r = subprocess.run([f"{root}/tools/kssh", host, cmd], input=inp, capture_output=True, timeout=120)
    if r.returncode != 0: sys.exit(f"ssh failed: {r.stderr.decode(errors='replace')[-300:]}")
    return r.stdout
geo = ssh("cat /sys/class/graphics/fb0/virtual_size /sys/class/graphics/fb0/stride; for f in /tmp/rossini-input.*; do case $f in *.moves) continue;; esac; [ -p $f ] && [ -d /proc/${f##*.} ] && echo $f && break; done").decode().split()
W, stride, fifo = int(geo[0].split(",")[0]), int(geo[1]), geo[2] if len(geo) > 2 else ""
H = round(W * 1448 / 1072)
S = W / 758.0
def q(l): return l.replace("'", "'\\''")   # (a typed apostrophe, inside the shell's single quotes)
def lines(ls):   # each line stamped as the input process does: /proc/uptime in centiseconds
    if not fifo: sys.exit("no app running (no /tmp/rossini-input.PID)")
    script = "cs=$(cut -d' ' -f1 /proc/uptime | tr -d .); " + "; ".join(
        f"echo \"$((cs + {i}))\" '{q(l)}' > {fifo}; usleep {int(d * 1000000)}" for i, (l, d) in enumerate(ls))
    ssh(script)
def px(x, y): return round(float(x) * S), round(float(y) * S)
i = 0
while i < len(args):
    a = args[i]
    if a == "tap":
        x, y = px(args[i + 1], args[i + 2]); i += 3
        lines([(f"down {x} {y} 0 0", 0.08), (f"up {x} {y} 0 0", 0.6)])
    elif a == "hold":
        x, y = px(args[i + 1], args[i + 2]); i += 3
        s = 1.0
        if i < len(args):
            try: s = float(args[i]); i += 1
            except ValueError: pass
        lines([(f"down {x} {y} 0 0", s), (f"up {x} {y} 0 0", 0.6)])
    elif a == "swipe":
        x, y = px(args[i + 1], args[i + 2]); x2, y2 = px(args[i + 3], args[i + 4]); i += 5
        steps = [(f"down {x} {y} 0 0", 0.05)]
        for k in range(1, 9):
            steps.append((f"move {round(x + (x2 - x) * k / 8)} {round(y + (y2 - y) * k / 8)} 0 0", 0.03))
        steps.append((f"up {x2} {y2} 0 0", 0.8))
        lines(steps)
    elif a == "type":
        words = args[i + 1].split(" "); i += 2
        ls = []
        keyw = {"enter", "space", "backspace", "delete", "tab", "esc", "left", "right", "up", "down", "home", "end"}
        for k, w in enumerate(words):
            if k: ls.append(("type space", 0.05))
            # (in a text of several words a key's name goes a letter a line: "down" stays a word, "up" moves no cursor)
            for p in (list(w) if len(words) > 1 and w.lower() in keyw else [w] if w else []): ls.append((f"type {p}", 0.05))
        lines(ls)
    elif a == "key":
        lines([(f"key {args[i + 1]}", 0.4)]); i += 2
    elif a == "launch":
        ssh(f"sh /mnt/us/rossini/launch.sh {args[i + 1]} > /dev/null 2>&1"); i += 2
        time.sleep(2.5)
        geo = ssh("for f in /tmp/rossini-input.*; do case $f in *.moves) continue;; esac; [ -p $f ] && [ -d /proc/${f##*.} ] && echo $f && break; done").decode().split()
        fifo = geo[0] if geo else ""
    elif a == "wait":
        time.sleep(float(args[i + 1])); i += 2
    elif a == "shot":
        out = args[i + 1]; i += 2
        raw = zlib.decompress(base64.b64decode(ssh(f"dd if=/dev/fb0 bs={stride} count={H} 2>/dev/null | gzip -c | base64")), 31)
        rows = b"".join(b"\0" + raw[y * stride:y * stride + W] for y in range(H))   # (a grey PNG by hand: no PIL needed)
        chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        with open(out, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 0, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))
        print(out)
    else:
        sys.exit(f"unknown action {a}")
