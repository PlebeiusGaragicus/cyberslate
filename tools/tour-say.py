#!/usr/bin/env python3
"""
tools/tour-say.py DIR [HOST] — a tour's narration in Micah v1, recorded only where it's new or its words changed (the
demo reel, 2026-12-05: the user, "I'd like the audio and voices and pictures to be kept such that it's easy to just
swap a part out and rebuild it").

DIR (docs/demo-reel/tour-N) has narration.tsv: a line each, "ID<tab>the words". Each ID's recording is DIR/ID.mp3;
DIR/narration.done keeps the words each was recorded from. A line whose mp3 is there with the same words is left
alone: nothing is asked of the Studio. The others go to ABVStudio's /v1/audio/speech from the Kindle (HOST, default
cyberslate.local: the key stays there, read from llm.env), as WAV, then MP3 here. Then tools/make-tour.py rebuilds.
VOICE (env): the voice id (default mine:0ccfdfea1671, Micah v1).
"""
import json, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main(a):
    if not a: sys.exit(__doc__)
    d, host = os.path.abspath(a[0]), a[1] if len(a) > 1 else "cyberslate.local"
    voice = os.environ.get("VOICE", "mine:0ccfdfea1671")
    lines = [l.rstrip("\n").split("\t", 1) for l in open(f"{d}/narration.tsv", encoding="utf-8") if "\t" in l]
    done_p = f"{d}/narration.done"
    done = dict(l.rstrip("\n").split("\t", 1) for l in open(done_p, encoding="utf-8") if "\t" in l) if os.path.exists(done_p) else {}
    todo = [(k, t) for k, t in lines if not (os.path.exists(f"{d}/{k}.mp3") and done.get(k) == f"{voice} {t}")]
    if not todo: print("tour-say: every line is recorded"); return
    T = tempfile.mkdtemp(prefix="say-")
    for k, t in todo:
        body = json.dumps({"input": t, "voice": voice, "response_format": "wav"})
        cmd = ('K=$(sed -n "s/^API_KEY=//p" /var/local/rossini/llm.env | tr -d "\\"\\r"); cat > /tmp/tour-say.json; '
               'printf "Authorization: Bearer %s\\n" "$K" | curl -sS -f -m 120 -H @- -H "Content-Type: application/json" '
               '--data-binary @/tmp/tour-say.json https://api.abvstudio.net/v1/audio/speech; rm -f /tmp/tour-say.json')
        r = subprocess.run([f"{ROOT}/tools/kssh", host, cmd], input=body.encode(), capture_output=True, timeout=180)
        if r.returncode != 0 or len(r.stdout) < 1000: sys.exit(f"tour-say: {k}: {r.stderr.decode(errors='replace')[-300:]}")
        open(f"{T}/{k}.wav", "wb").write(r.stdout)
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", f"{T}/{k}.wav", "-c:a", "libmp3lame", "-b:a", "96k", f"{d}/{k}.mp3"], check=True)
        done[k] = f"{voice} {t}"
        with open(done_p, "w", encoding="utf-8") as f: f.write("".join(f"{x}\t{done[x]}\n" for x, _ in lines if x in done))
        print(f"tour-say: {k} recorded ({len(r.stdout) / 48000:.1f} s)")


if __name__ == "__main__":
    main(sys.argv[1:])
