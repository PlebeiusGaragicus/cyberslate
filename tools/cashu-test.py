#!/usr/bin/env python3
"""
tools/cashu-test.py — Cashu & Seeds end-to-end tap + security test on the Mac.

1. Mock vault UI flow: Home (unlocked) -> Send -> trusted `.secure` confirm card -> Send QR ->
   Coins -> Mints -> Seeds -> Vault Settings -> Lock -> Locked privacy screen -> Receive offline.
2. Real encrypted vault (`rossini-vault-host` with CS_VAULT_KDF_FAST=1):
   - Role isolation: `app` role cannot call `init`, `unlock`, `pay_confirm`, `backup_words`,
     `seeds_save_testnet`, or `wipe_vault`; `receive` role can only call `accept`.
   - Locked privacy: `summary`, `coins`, `history`, `seeds_list` all refused while locked.
   - Mainnet seed save refusal: `seeds_save_testnet` refuses `net="main"` even as `trusted`.
   - Ephemeral mainnet generation works and returns `saved: false`.

Usage: python3 -I tools/cashu-test.py [BUILD_DIR/rossini-host]
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
ok: list[bool] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    ok.append(bool(cond))
    msg = ("ok   " if cond else "FAIL ") + name
    if not cond and detail:
        msg += f" ({detail})"
    print(msg)


def find_vault_host() -> str | None:
    candidates = [
        os.environ.get("ROSSINI_VAULT_BIN", ""),
        f"{ROOT}/.build/cashu/rossini-vault-host",
        f"{os.path.dirname(ROOT)}/.build/cashu/rossini-vault-host",
    ]
    for p in candidates:
        if p and os.access(p, os.X_OK):
            return p
    return None


def test_ui(vault_bin: str) -> None:
    env = {
        "ROSSINI_VAULT_BIN": vault_bin,
        "ROSSINI_VAULT_MOCK": "1",
        "KAPPS_PREVIEW": "1",
        "ROSSINI_PY_TRACE": "1",
    }
    s = Slate("cashu", host=host, env=env, wait=2.2)
    try:
        # 1. Home unlocked renders cleanly without Python crash
        shot1 = f"{s.tmp}/home.png"
        check("cashu home draws", s.shot(shot1) and os.path.getsize(shot1) > 1000)
        pylog_path = f"{s.home}/logs/pyapp-cashu.txt"
        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("cashu starts cleanly (no crash)", "CRASH" not in pylog, pylog[-200:])
        check("vault status & summary returned ok=true", '"ev": "vault", "id": 1, "ok": true' in pylog and '"balance": 12286' in pylog, pylog[-300:])

        # 2. Tap Send (x=557, y=384) -> enter 100 -> Pay 100 sat -> opens trusted `.secure` vault_pay
        s.tap(557, 384, wait=0.7)          # Send
        s.tap(142, 372, wait=0.35)         # 1
        s.tap(379, 660, wait=0.35)         # 0
        s.tap(379, 660, wait=0.35)         # 0
        s.tap(379, 959, wait=0.8)          # Pay 100 sat -> pushes trusted C vault_pay
        # Tap Pay on confirm card (x=536, y=579) -> renders Send QR
        s.tap(536, 579, wait=0.9)
        shot_qr = f"{s.tmp}/send_qr.png"
        check("Trusted Send QR screen renders", s.shot(shot_qr) and os.path.getsize(shot_qr) > 1000)
        # Back out of Send QR -> deghosts panel & returns to Home; Python gets {"ev":"secure",...,"ok":true}
        s.tap(44, 44, wait=1.8)
        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("Send completed via trusted vault_pay screen", '"ev": "secure"' in pylog and '"action": "paid"' in pylog, pylog[-300:])

        # 3. Visit Coins, Mints, Seeds, Receive
        s.tap(142, 465, wait=0.7)          # Coins
        shot_coins = f"{s.tmp}/coins.png"
        check("Coins screen renders", s.shot(shot_coins) and os.path.getsize(shot_coins) > 1000)
        s.tap(44, 44, wait=0.6)

        s.tap(379, 465, wait=0.7)          # Mints
        shot_mints = f"{s.tmp}/mints.png"
        check("Mints screen renders", s.shot(shot_mints) and os.path.getsize(shot_mints) > 1000)
        s.tap(44, 44, wait=0.6)

        s.tap(615, 465, wait=0.7)          # Seeds
        shot_seeds = f"{s.tmp}/seeds.png"
        check("Seeds screen renders", s.shot(shot_seeds) and os.path.getsize(shot_seeds) > 1000)
        s.tap(44, 44, wait=0.6)

        s.tap(200, 384, wait=0.7)          # Receive
        s.tap(379, 959, wait=0.9)          # Start Offline Receive
        shot_rx = f"{s.tmp}/receive.png"
        check("Offline Receive QR renders", s.shot(shot_rx) and os.path.getsize(shot_rx) > 1000)
        s.tap(379, 959, wait=0.6)          # Stop Receive
        s.tap(44, 44, wait=0.6)

        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("visited all Cashu screens", all(f"push {nm}" in pylog for nm in ("send", "coins", "mints", "seeds", "receive")), pylog[-300:])
        check("no Python exceptions during full Cashu walkthrough", "CRASH" not in pylog and "Traceback" not in pylog, pylog[-300:])
    finally:
        s.close()


def test_real_vault_ipc(vault_bin: str) -> None:
    tmp = tempfile.mkdtemp(prefix="vault-test-")
    try:
        vdir = f"{tmp}/data"
        wdir = f"{tmp}/work"
        env = dict(os.environ, CS_VAULT_KDF_FAST="1")
        p = subprocess.Popen(
            [vault_bin, "--dir", vdir, "--work", wdir],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
        )
        assert p.stdin and p.stdout
        seq = [0]

        def call(role: str, cmd: str, args: dict | None = None) -> dict:
            seq[0] += 1
            req = {"id": seq[0], "role": role, "cmd": cmd, "args": args or {}}
            p.stdin.write(json.dumps(req) + "\n")
            p.stdin.flush()
            line = p.stdout.readline()
            return json.loads(line)

        st = call("app", "status")
        check("vault starts uninitialized & locked", st["ok"] and not st["result"]["initialized"] and st["result"]["locked"])

        # App role must be refused on init
        r = call("app", "init", {"passphrase_words": ["abandon", "ability", "able", "about", "above", "absent"]})
        check("app role refused on init", not r["ok"])

        # Trusted init succeeds
        pw = ["abandon", "ability", "able", "about", "above", "absent"]
        r = call("trusted", "init", {"passphrase_words": pw})
        check("trusted init creates encrypted vault", r["ok"] and r["result"]["initialized"] and len(r["result"]["words"]) == 12)

        # App role cannot read backup words or pay or wipe
        check("app role refused on backup_words", not call("app", "backup_words")["ok"])
        check("app role refused on pay_amount_confirm", not call("app", "pay_amount_confirm", {"mint": "https://x", "amount": 1})["ok"])
        check("app role refused on wipe_vault", not call("app", "wipe_vault")["ok"])
        check("app role refused on seeds_save_testnet", not call("app", "seeds_save_testnet", {"net": "test", "words": ["abandon"] * 11 + ["about"]})["ok"])

        # Mainnet seed save MUST be refused even for trusted role
        test_words = ["abandon"] * 11 + ["about"]
        r_main = call("trusted", "seeds_save_testnet", {"label": "no", "net": "main", "words": test_words})
        check("trusted seeds_save_testnet refuses mainnet", not r_main["ok"])

        # Ephemeral mainnet seed generation works and never saves
        r_eph = call("trusted", "seeds_generate_ephemeral", {"mode": "random", "nwords": 12, "net": "main"})
        check("ephemeral mainnet seed gen succeeds with saved=false", r_eph["ok"] and r_eph["result"]["saved"] is False and len(r_eph["result"]["words"]) == 12)

        # Lock hides summary/history/seeds_list
        call("app", "lock")
        check("locked vault refuses summary", not call("app", "summary")["ok"])
        check("locked vault refuses history", not call("app", "history")["ok"])
        check("locked vault refuses seeds_list", not call("app", "seeds_list")["ok"])
        check("app role refused on unlock", not call("app", "unlock", {"passphrase_words": pw})["ok"])
        check("trusted unlock reopens vault", call("trusted", "unlock", {"passphrase_words": pw})["ok"])

        # Receive role can ONLY call accept
        check("receive role refused on status", not call("receive", "status")["ok"])

        # Real-vault Seeds schema parity: save testnet seed, list, addresses, check, finals/finish
        r_chk = call("app", "seeds_check", {"words": test_words})
        check("real vault seeds_check succeeds", r_chk["ok"] and r_chk["result"]["valid"] is True)
        r_save = call("trusted", "seeds_save_testnet", {"label": "Test1", "net": "test", "words": test_words})
        check("trusted seeds_save_testnet saves testnet seed", r_save["ok"] and r_save["result"]["net"] == "test")
        sid = r_save["result"]["id"]
        r_list = call("app", "seeds_list")
        check("seeds_list returns saved seed with followed field",
              r_list["ok"] and len(r_list["result"]["items"]) == 1 and "followed" in r_list["result"]["items"][0])
        r_addr = call("app", "seeds_addresses", {"id": sid, "chain": 0, "from": 0, "count": 2})
        check("seeds_addresses returns chain/i/path/address",
              r_addr["ok"] and r_addr["result"]["addresses"][0]["path"] == "m/84'/1'/0'/0/0"
              and r_addr["result"]["addresses"][0]["i"] == 0
              and r_addr["result"]["addresses"][0]["chain"] == 0)
        r_fin = call("trusted", "seeds_generate_ephemeral", {"mode": "finals", "words": test_words[:11]})
        check("seeds_generate_ephemeral finals returns 128 choices",
              r_fin["ok"] and len(r_fin["result"]["finals"]) == 128 and "about" in r_fin["result"]["finals"])
        r_end = call("trusted", "seeds_generate_ephemeral", {"mode": "finish", "words": test_words[:11], "pick": "about", "net": "test"})
        check("seeds_generate_ephemeral finish returns 12 words",
              r_end["ok"] and len(r_end["result"]["words"]) == 12 and r_end["result"]["saved"] is False)

        p.stdin.close()
        p.wait(timeout=5)

        # Active idle auto-lock test: vault locks and wipes wallet.redb without any IPC traffic
        p2 = subprocess.Popen(
            [vault_bin, "--dir", vdir, "--work", wdir],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=dict(env, CS_VAULT_IDLE_SECS="1"),
        )
        assert p2.stdin and p2.stdout
        p2.stdin.write(json.dumps({"id": 1, "role": "trusted", "cmd": "unlock", "args": {"passphrase_words": pw}}) + "\n")
        p2.stdin.flush()
        u2 = json.loads(p2.stdout.readline())
        check("idle-test unlock succeeds", u2["ok"] and not u2["result"]["locked"])
        check("wallet.redb exists while unlocked", os.path.exists(f"{wdir}/wallet.redb"))
        time.sleep(1.4)
        check("active idle auto-lock wipes wallet.redb without new IPC", not os.path.exists(f"{wdir}/wallet.redb"))
        p2.stdin.write(json.dumps({"id": 2, "role": "app", "cmd": "status", "args": {}}) + "\n")
        p2.stdin.flush()
        st2 = json.loads(p2.stdout.readline())
        check("status after idle auto-lock reports locked=true", st2["ok"] and st2["result"]["locked"] is True)
        p2.stdin.close()
        p2.wait(timeout=5)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


vault_bin = find_vault_host()
if not vault_bin:
    check("rossini-vault-host binary present", False, "run tools/build-vault.sh --host first")
else:
    test_real_vault_ipc(vault_bin)
    test_ui(vault_bin)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
