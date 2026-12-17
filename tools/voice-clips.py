#!/usr/bin/env python3
"""
tools/voice-clips.py [HOST] — the few words the CyberSlate says by itself, recorded once and shipped (device/spoken/).

device/spoken/clips.tsv has a line each, "NAME<tab>the words"; each NAME's recording is device/spoken/NAME.wav (16 kHz
mono, what cyberslate-mic plays into the headset over the call audio: MIC_SAY_REC, MIC_SAY_OFF) and clips.done keeps
the voice and words it was made from. A clip that is there with the same voice and words is left alone: nothing is
asked of the Studio. The others go to ABVStudio's /v1/audio/speech from the Kindle (HOST, default ssh/host: the key
stays there), once each, then are trimmed and levelled here (ffmpeg).
VOICE (env): the voice id (default bm_george, the voice of the slate's calls).
"""
import json, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
D = f"{ROOT}/device/spoken"


def main(a):
    host = a[0] if a else open(f"{ROOT}/ssh/host").read().strip() if os.path.exists(f"{ROOT}/ssh/host") else "cyberslate.local"
    voice = os.environ.get("VOICE", "bm_george")
    lines = [l.rstrip("\n").split("\t", 1) for l in open(f"{D}/clips.tsv", encoding="utf-8") if "\t" in l]
    done_p = f"{D}/clips.done"
    done = dict(l.rstrip("\n").split("\t", 1) for l in open(done_p, encoding="utf-8") if "\t" in l) if os.path.exists(done_p) else {}
    todo = [(k, t) for k, t in lines if not (os.path.exists(f"{D}/{k}.wav") and done.get(k) == f"{voice} {t}")]
    if not todo: print("voice-clips: every clip is recorded"); return
    T = tempfile.mkdtemp(prefix="clips-")
    for k, t in todo:
        body = json.dumps({"input": t, "voice": voice, "response_format": "wav"})
        cmd = ('K=$(sed -n "s/^API_KEY=//p" /var/local/cyberslate/voice.env | tr -d "\\"\\r"); '
               '[ -n "$K" ] || K=$(sed -n "s/^API_KEY=//p" /var/local/cyberslate/llm.env | tr -d "\\"\\r"); cat > /tmp/voice-clip.json; '
               'printf "Authorization: Bearer %s\\n" "$K" | curl -sS -f -m 120 -H @- -H "Content-Type: application/json" '
               '--data-binary @/tmp/voice-clip.json https://api.abvstudio.net/v1/audio/speech; rm -f /tmp/voice-clip.json')
        r = subprocess.run([f"{ROOT}/tools/kssh", host, cmd], input=body.encode(), capture_output=True, timeout=180)
        if r.returncode != 0 or len(r.stdout) < 1000: sys.exit(f"voice-clips: {k}: {r.stderr.decode(errors='replace')[-300:]}")
        open(f"{T}/{k}.wav", "wb").write(r.stdout)
        # (the quiet before the first word goes: the answer begins at once; the level as the other clips')
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", f"{T}/{k}.wav", "-af",
                        "silenceremove=start_periods=1:start_threshold=-45dB,loudnorm=I=-18:TP=-2,apad=pad_dur=0.15",
                        "-ac", "1", "-ar", "16000", "-c:a", "pcm_s16le", "-bitexact", "-map_metadata", "-1", f"{D}/{k}.wav"], check=True)
        done[k] = f"{voice} {t}"
        with open(done_p, "w", encoding="utf-8") as f: f.write("".join(f"{x}\t{done[x]}\n" for x, _ in lines if x in done))
        print(f"voice-clips: {k} recorded ({(os.path.getsize(f'{D}/{k}.wav') - 44) / 32000:.1f} s)")


if __name__ == "__main__":
    main(sys.argv[1:])
