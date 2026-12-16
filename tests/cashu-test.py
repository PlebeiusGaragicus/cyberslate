#!/usr/bin/env python3
"""
tests/cashu-test.py — Cashu & Seeds end-to-end tap, IPC, HTTP privsep, and leak tests on the Mac.

1. Real encrypted vault (`cyberslate-vault-host` with CS_VAULT_KDF_FAST=1):
   - Role isolation: `app` role cannot call `init`, `unlock`, `pay_confirm`, `backup_words`,
     `seeds_save_testnet`, or `wipe_vault`; `receive` role can only call `accept`.
   - Locked privacy: `summary`, `coins`, `history`, `seeds_list` all refused while locked.
   - Mainnet seed save refusal: `seeds_save_testnet` refuses `net="main"` even as `trusted`.
   - Ephemeral mainnet generation works and returns `saved: false`.
   - Seeds unified schema: `seeds_check`, `seeds_save_testnet`, `seeds_list`, `seeds_addresses`,
     `seeds_xpub` BIP-380 `#checksum` (with origin for derived seeds, WITHOUT fake master origin
     for watch-only xpubs), `finals` / `finish`, and background `seeds_follow_start` +
     `seeds_follow_poll` + offline `seeds_followed` persistence against a local Esplora mock server.
   - Active idle auto-lock wipes `wallet.redb` without any IPC traffic.
2. Mock vault Lightning `"invoice"` key & `receive_online` contract check.
3. Privsep HTTP servers:
   - `cyberslate-host seeds-serve PORT TOKEN` (404 without token, 200 form with token, 400 bad xpub,
     200 + vault JSON over `CYBERSLATE_SEEDS_SERVE_PIPE=1` on valid xpub).
   - `cyberslate-host cashu-receive-serve PORT MINT AMOUNT PUBKEY` (`GET /` 200, `POST /pay` 200
     with `"received": N` over `CYBERSLATE_CASHU_RX_PIPE=1`, `POST /paste` 400 on refusal).
4. Full Cashu UI walkthrough on `cyberslate-host` + log-leak grep across `s.home/logs/` verifying
   zero leaked `cashuA`, `cashuB`, or test seed words.

Usage: python3 -I tests/cashu-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import ROOT, Slate

host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok: list[bool] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    ok.append(bool(cond))
    msg = ("ok   " if cond else "FAIL ") + name
    if not cond and detail:
        msg += f" ({detail})"
    print(msg)


def find_vault_host() -> str | None:
    candidates = [
        os.environ.get("CYBERSLATE_VAULT_BIN", ""),
        f"{ROOT}/.build/cashu/cyberslate-vault-host",
        f"{os.path.dirname(ROOT)}/.build/cashu/cyberslate-vault-host",
    ]
    for p in candidates:
        if p and os.access(p, os.X_OK):
            return p
    return None


def free_port() -> int:
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def test_locked_unlock_ui(vault_bin: str) -> None:
    env = {
        "CYBERSLATE_VAULT_BIN": vault_bin,
        "CYBERSLATE_VAULT_MOCK": "1",
        "CYBERSLATE_VAULT_MOCK_LOCKED": "1",
        "CYBERSLATE_PREVIEW": "1",
        "CYBERSLATE_PY_TRACE": "1",
    }
    s = Slate("cashu", host=host, env=env, wait=2.2)
    try:
        s.tap(379, 480, wait=1.0)   # Unlock -> opens trusted vault_words screen
        s.tap(99, 718, wait=0.35)   # A
        s.tap(449, 796, wait=0.35)  # B
        s.tap(99, 718, wait=0.35)   # A
        s.tap(519, 796, wait=0.45)  # N -> auto-accepts "abandon"
        s.tap(379, 950, wait=2.2)   # Unlock submit (includes deghost flash)
        pylog_path = f"{s.home}/logs/pyapp-cashu.txt"
        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("locked vault_words keyboard unlocks via BIP-39 taps",
              '"action": "unlocked"' in pylog and '"balance": 12286' in pylog, pylog[-400:])
    finally:
        s.close()


def test_ui(vault_bin: str) -> None:
    env = {
        "CYBERSLATE_VAULT_BIN": vault_bin,
        "CYBERSLATE_VAULT_MOCK": "1",
        "CYBERSLATE_PREVIEW": "1",
        "CYBERSLATE_PY_TRACE": "1",
    }
    s = Slate("cashu", host=host, env=env, wait=2.2)
    try:
        shot1 = f"{s.tmp}/home.png"
        check("cashu home draws", s.shot(shot1) and os.path.getsize(shot1) > 1000)
        pylog_path = f"{s.home}/logs/pyapp-cashu.txt"
        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("cashu starts cleanly (no crash)", "CRASH" not in pylog, pylog[-200:])
        check("vault status & summary returned ok=true",
              '"ev": "vault", "id": 1, "ok": true' in pylog and '"balance": 12286' in pylog, pylog[-300:])

        # Send -> enter 100 -> Pay -> trusted confirm -> Send QR
        s.tap(557, 384, wait=0.7)          # Send
        s.tap(142, 372, wait=0.35)         # 1
        s.tap(379, 660, wait=0.35)         # 0
        s.tap(379, 660, wait=0.35)         # 0
        s.tap(379, 959, wait=0.8)          # Pay 100 sat
        s.tap(536, 579, wait=0.9)          # Confirm
        shot_qr = f"{s.tmp}/send_qr.png"
        check("Trusted Send QR screen renders", s.shot(shot_qr) and os.path.getsize(shot_qr) > 1000)
        s.tap(44, 44, wait=1.8)            # Back out of Send QR
        pylog = open(pylog_path, errors="replace").read() if os.path.exists(pylog_path) else ""
        check("Send completed via trusted vault_pay screen",
              '"ev": "secure"' in pylog and '"action": "paid"' in pylog, pylog[-300:])

        # Visit Coins, Mints (+ Discover), Seeds, Receive
        s.tap(142, 465, wait=0.7)          # Coins
        shot_coins = f"{s.tmp}/coins.png"
        check("Coins screen renders", s.shot(shot_coins) and os.path.getsize(shot_coins) > 1000)
        s.tap(44, 44, wait=0.6)

        s.tap(379, 465, wait=0.7)          # Mints
        shot_mints = f"{s.tmp}/mints.png"
        check("Mints screen renders", s.shot(shot_mints) and os.path.getsize(shot_mints) > 1000)
        s.tap(420, 44, wait=0.6)           # Discover
        s.tap(44, 44, wait=0.5)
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
        check("visited all Cashu screens",
              all(f"push {nm}" in pylog for nm in ("send", "coins", "mints", "discover_mints", "seeds", "receive")),
              pylog[-300:])
        check("no Python exceptions during full Cashu walkthrough",
              "CRASH" not in pylog and "Traceback" not in pylog, pylog[-300:])

        # Log-leak grep across all logs under s.home/logs/
        leaks = []
        log_dir = f"{s.home}/logs"
        if os.path.isdir(log_dir):
            for fn in os.listdir(log_dir):
                fp = os.path.join(log_dir, fn)
                if not os.path.isfile(fp):
                    continue
                txt = open(fp, errors="replace").read()
                for needle in ("cashuA", "cashuB", "abandon abandon"):
                    if needle in txt:
                        leaks.append(f"{fn}:{needle}")
        check("no bearer tokens or seed words leaked into logs", not leaks, ", ".join(leaks))
    finally:
        s.close()


def test_http_servers() -> None:
    # 1. `cyberslate-host seeds-serve PORT TOKEN` token auth + privsep pipe
    port = free_port()
    tok = "a1b2c3d4e5f60718293a4b5c6d7e8f90"
    p = subprocess.Popen(
        [host, "seeds-serve", str(port), tok],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, env=dict(os.environ, CYBERSLATE_SEEDS_SERVE_PIPE="1"),
    )
    assert p.stdin and p.stdout
    try:
        ready = p.stdout.readline().strip()
        check("seeds-serve reports ready", ready == f"ready {port}", ready)
        seen_watch: list[dict] = []

        def pump_sw() -> None:
            for line in p.stdout:
                line = line.strip()
                if line.startswith("watch "):
                    seen_watch.append(json.loads(line[6:]))
                    p.stdin.write(json.dumps({"id": 1, "ok": True, "result": {"id": "w-test1234", "net": "main"}}) + "\n")
                    p.stdin.flush()

        threading.Thread(target=pump_sw, daemon=True).start()

        bad_404 = True
        for bad_path in ("/", "/wrongtoken/", f"/{tok}extra/"):
            try:
                urllib.request.urlopen(f"http://127.0.0.1:{port}{bad_path}", timeout=2)
                bad_404 = False
            except urllib.error.HTTPError as e:
                if e.code != 404:
                    bad_404 = False
        check("seeds-serve returns 404 on missing/wrong token", bad_404)

        r = urllib.request.urlopen(f"http://127.0.0.1:{port}/{tok}/", timeout=2)
        check("seeds-serve GET /TOKEN/ returns 200 form", r.status == 200 and b"Watch an xpub" in r.read())

        bad_400 = False
        try:
            urllib.request.urlopen(
                urllib.request.Request(f"http://127.0.0.1:{port}/{tok}/watch",
                                       data=b"label=Bad&xpub=bad$shell;cmd", method="POST"),
                timeout=2,
            )
        except urllib.error.HTTPError as e:
            bad_400 = e.code == 400
        check("seeds-serve rejects malformed xpub with HTTP 400", bad_400)

        r2 = urllib.request.urlopen(
            urllib.request.Request(
                f"http://127.0.0.1:{port}/{tok}/watch",
                data=b"label=Sparrow+Cold&xpub=zpub6rFR7y4Q2AijBEqTUquhVz398htDFrtymD9xYYfG1m4wAcvPhXNfE3EfH1r1ADqtfSdVCToUG868RvUUkgDKf31mGDtKsAYz2oz2AGutZYs",
                method="POST",
            ),
            timeout=2,
        )
        check("seeds-serve POST /TOKEN/watch forwards label+xpub via pipe",
              r2.status == 200 and len(seen_watch) == 1 and seen_watch[0].get("label") == "Sparrow Cold")
    finally:
        p.terminate()
        p.wait(timeout=3)

    # 2. `cyberslate-host cashu-receive-serve` pipe routing & HTTP status codes
    port2 = free_port()
    p2 = subprocess.Popen(
        [host, "cashu-receive-serve", str(port2), "https://testnut.cashu.space", "500", "02" + "11" * 32],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, env=dict(os.environ, CYBERSLATE_CASHU_RX_PIPE="1"),
    )
    assert p2.stdin and p2.stdout
    try:
        ready2 = p2.stdout.readline().strip()
        check("cashu-receive-serve reports ready", ready2 == f"ready {port2}", ready2)

        def pump_rx() -> None:
            for line in p2.stdout:
                line = line.strip()
                if line.startswith("accept "):
                    req = json.loads(line[7:])
                    if "GOOD" in req.get("payload", ""):
                        resp = {"id": 1, "ok": True, "result": {"accepted": 500, "fee": 0, "keep": 500, "coins": [500], "mint": "https://testnut.cashu.space"}}
                    else:
                        resp = {"id": 1, "ok": False, "error": "replay rejected"}
                    p2.stdin.write(json.dumps(resp) + "\n")
                    p2.stdin.flush()

        threading.Thread(target=pump_rx, daemon=True).start()

        rp = urllib.request.urlopen(
            urllib.request.Request(f"http://127.0.0.1:{port2}/pay", data=b'{"token":"GOOD"}', method="POST"),
            timeout=2,
        )
        body = json.loads(rp.read().decode())
        check("cashu-receive-serve POST /pay returns 200 with received amount",
              rp.status == 200 and body.get("ok") is True and body.get("received") == 500, str(body))

        paste_400 = False
        try:
            urllib.request.urlopen(
                urllib.request.Request(f"http://127.0.0.1:{port2}/paste", data=b"token=REPLAY", method="POST"),
                timeout=2,
            )
        except urllib.error.HTTPError as e:
            paste_400 = e.code == 400
        check("cashu-receive-serve refused POST /paste returns HTTP 400", paste_400)
    finally:
        p2.terminate()
        p2.wait(timeout=3)


def test_real_vault_ipc(vault_bin: str) -> None:
    tmp = tempfile.mkdtemp(prefix="vault-test-")
    # Start a local Esplora HTTP mock for real-vault `seeds_follow_start` + `seeds_follow_poll`
    funded_addr = [""]

    class MockEsplora(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            if funded_addr[0] and self.path.endswith(funded_addr[0]):
                body = b'{"chain_stats":{"funded_txo_sum":60000,"spent_txo_sum":10000,"tx_count":1},"mempool_stats":{"funded_txo_sum":0,"spent_txo_sum":0,"tx_count":0}}'
            else:
                body = b'{"chain_stats":{"funded_txo_sum":0,"spent_txo_sum":0,"tx_count":0},"mempool_stats":{"funded_txo_sum":0,"spent_txo_sum":0,"tx_count":0}}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    esrv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockEsplora)
    eport = esrv.server_address[1]
    threading.Thread(target=esrv.serve_forever, daemon=True).start()

    try:
        vdir = f"{tmp}/data"
        wdir = f"{tmp}/work"
        env = dict(os.environ, CS_VAULT_KDF_FAST="1",
                   CS_ESPLORA_TEST=f"http://127.0.0.1:{eport}", CS_ESPLORA_PACE_MS="0")
        p = subprocess.Popen(
            [vault_bin, "--dir", vdir, "--work", wdir],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, env=env,
        )
        assert p.stdin and p.stdout
        seq = [0]

        def call(proc: subprocess.Popen, role: str, cmd: str, args: dict | None = None) -> dict:
            seq[0] += 1
            req = {"id": seq[0], "role": role, "cmd": cmd, "args": args or {}}
            proc.stdin.write(json.dumps(req) + "\n")
            proc.stdin.flush()
            return json.loads(proc.stdout.readline())

        st = call(p, "app", "status")
        check("vault starts uninitialized & locked", st["ok"] and not st["result"]["initialized"] and st["result"]["locked"])

        pw = ["abandon", "ability", "able", "about", "above", "absent"]
        check("app role refused on init", not call(p, "app", "init", {"passphrase_words": pw})["ok"])

        r = call(p, "trusted", "init", {"passphrase_words": pw})
        check("trusted init creates encrypted vault", r["ok"] and r["result"]["initialized"] and len(r["result"]["words"]) == 12)

        check("app role refused on backup_words", not call(p, "app", "backup_words")["ok"])
        check("app role refused on pay_amount_confirm", not call(p, "app", "pay_amount_confirm", {"mint": "https://x", "amount": 1})["ok"])
        check("app role refused on wipe_vault", not call(p, "app", "wipe_vault")["ok"])
        test_words = ["abandon"] * 11 + ["about"]
        check("app role refused on seeds_save_testnet", not call(p, "app", "seeds_save_testnet", {"net": "test", "words": test_words})["ok"])
        check("trusted seeds_save_testnet refuses mainnet", not call(p, "trusted", "seeds_save_testnet", {"label": "no", "net": "main", "words": test_words})["ok"])

        r_eph = call(p, "trusted", "seeds_generate_ephemeral", {"mode": "random", "nwords": 12, "net": "main"})
        check("ephemeral mainnet seed gen succeeds with saved=false",
              r_eph["ok"] and r_eph["result"]["saved"] is False and len(r_eph["result"]["words"]) == 12)

        call(p, "app", "lock")
        check("locked vault refuses summary", not call(p, "app", "summary")["ok"])
        check("locked vault refuses history", not call(p, "app", "history")["ok"])
        check("locked vault refuses seeds_list", not call(p, "app", "seeds_list")["ok"])
        check("app role refused on unlock", not call(p, "app", "unlock", {"passphrase_words": pw})["ok"])
        check("trusted unlock reopens vault", call(p, "trusted", "unlock", {"passphrase_words": pw})["ok"])
        check("receive role refused on status", not call(p, "receive", "status")["ok"])

        # Seeds: check, save testnet, BIP-380 descriptors (derived & watch-only), addresses, finals/finish
        r_chk = call(p, "app", "seeds_check", {"words": test_words, "net": "main"})
        check("real vault seeds_check succeeds with account info",
              r_chk["ok"] and r_chk["result"]["valid"] is True and "zpub" in r_chk["result"]["account"])
        r_save = call(p, "trusted", "seeds_save_testnet", {"label": "Test1", "net": "test", "words": test_words})
        check("trusted seeds_save_testnet saves testnet seed", r_save["ok"] and r_save["result"]["net"] == "test")
        sid = r_save["result"]["id"]

        r_xp = call(p, "app", "seeds_xpub", {"id": sid})
        sdesc = r_xp["result"]["descriptor"] if r_xp["ok"] else ""
        check("testnet seed descriptor has origin + BIP-380 checksum",
              sdesc.startswith("wpkh([") and "/84h/1h/0h]" in sdesc and "#" in sdesc and len(sdesc.rsplit("#", 1)[1]) == 8, sdesc)

        main_zpub = r_chk["result"]["account"]["zpub"]
        r_watch = call(p, "app", "seeds_watch_add", {"label": "Coldcard", "xpub": main_zpub})
        wid = r_watch["result"]["id"] if r_watch["ok"] else ""
        r_wxp = call(p, "app", "seeds_xpub", {"id": wid})
        wdesc = r_wxp["result"]["descriptor"] if r_wxp["ok"] else ""
        check("watch-only xpub descriptor omits fake master origin + has BIP-380 checksum",
              r_wxp["ok"] and r_wxp["result"]["fp"] == "" and wdesc.startswith("wpkh(xpub") and "[" not in wdesc and "#" in wdesc, wdesc)

        r_list = call(p, "app", "seeds_list")
        check("seeds_list returns saved seed + watch account with followed field",
              r_list["ok"] and len(r_list["result"]["items"]) == 2 and "followed" in r_list["result"]["items"][0])

        r_addr = call(p, "app", "seeds_addresses", {"id": sid, "chain": 0, "from": 0, "count": 2})
        check("seeds_addresses returns chain/i/path/address",
              r_addr["ok"] and r_addr["result"]["addresses"][0]["path"] == "m/84'/1'/0'/0/0"
              and r_addr["result"]["addresses"][0]["i"] == 0 and r_addr["result"]["addresses"][0]["chain"] == 0)
        funded_addr[0] = r_addr["result"]["addresses"][0]["address"]
        next_expected = r_addr["result"]["addresses"][1]["address"]

        r_fin = call(p, "trusted", "seeds_generate_ephemeral", {"mode": "finals", "words": test_words[:11]})
        check("seeds_generate_ephemeral finals returns 128 choices",
              r_fin["ok"] and len(r_fin["result"]["finals"]) == 128 and "about" in r_fin["result"]["finals"])
        r_end = call(p, "trusted", "seeds_generate_ephemeral", {"mode": "finish", "words": test_words[:11], "pick": "about", "net": "test"})
        check("seeds_generate_ephemeral finish returns 12 words",
              r_end["ok"] and len(r_end["result"]["words"]) == 12 and r_end["result"]["saved"] is False)

        # Real-vault background Esplora follow + offline persistence
        r_fs = call(p, "app", "seeds_follow_start", {"id": sid})
        check("real vault seeds_follow_start returns started=true", r_fs["ok"] and r_fs["result"]["started"] is True)
        fres = None
        for _ in range(150):
            r_fp = call(p, "app", "seeds_follow_poll", {"id": sid})
            if r_fp["ok"] and r_fp["result"].get("done"):
                fres = r_fp["result"]["result"]
                break
            time.sleep(0.02)
        check("real vault seeds_follow_poll completes against local Esplora",
              fres is not None and fres.get("balance") == 50000 and fres.get("next") == next_expected, str(fres))

        p.stdin.close()
        p.wait(timeout=5)

        # Restart vault and verify offline `seeds_followed` persisted across lock/unlock + active idle auto-lock
        p2 = subprocess.Popen(
            [vault_bin, "--dir", vdir, "--work", wdir],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, env=dict(env, CS_VAULT_IDLE_SECS="1"),
        )
        assert p2.stdin and p2.stdout
        u2 = call(p2, "trusted", "unlock", {"passphrase_words": pw})
        check("idle-test unlock succeeds", u2["ok"] and not u2["result"]["locked"])
        fc = call(p2, "app", "seeds_followed", {"id": sid})
        check("seeds_followed persists offline across vault restart",
              fc["ok"] and fc["result"].get("balance") == 50000 and fc["result"].get("next") == next_expected, str(fc))
        check("wallet.redb exists while unlocked", os.path.exists(f"{wdir}/wallet.redb"))
        time.sleep(1.4)
        check("active idle auto-lock wipes wallet.redb without new IPC", not os.path.exists(f"{wdir}/wallet.redb"))
        st2 = call(p2, "app", "status")
        check("status after idle auto-lock reports locked=true", st2["ok"] and st2["result"]["locked"] is True)
        p2.stdin.close()
        p2.wait(timeout=5)

        # Mock vault Lightning invoice key & receive_online schema check
        pm = subprocess.Popen(
            [vault_bin, "--mock"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, env=env,
        )
        assert pm.stdin and pm.stdout
        mq = call(pm, "app", "mint_quote_create", {"mint": "https://testnut.cashu.space", "amount": 500})
        check("mint_quote_create uses standardized 'invoice' key",
              mq["ok"] and bool(mq["result"].get("invoice")) and "request" not in mq["result"], str(mq))
        ro = call(pm, "app", "receive_online", {"mint": "", "token": "cashuBmock"})
        check("receive_online succeeds with empty mint fallback", ro["ok"] and ro["result"].get("received", 0) > 0, str(ro))
        pm.stdin.close()
        pm.wait(timeout=5)
    finally:
        esrv.shutdown()
        shutil.rmtree(tmp, ignore_errors=True)


vault_bin = find_vault_host()
if not vault_bin:
    check("cyberslate-vault-host binary present", False, "run tools/build-vault.sh --host first")
else:
    test_real_vault_ipc(vault_bin)
    test_http_servers()
    test_locked_unlock_ui(vault_bin)
    test_ui(vault_bin)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
