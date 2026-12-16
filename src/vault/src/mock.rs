//! Deterministic mock vault (`cyberslate-vault --mock`) for Mac screenshots, tap tests, and user guides.
//! Obeys the exact same role separation and lock/unlock rules without touching real keys, flash, or network.

use serde_json::{json, Value};

use crate::protocol::{Request, Role};
use crate::seeds;

pub struct MockVault {
    initialized: bool,
    locked: bool,
    advisory_cap_sats: u64,
    coins: Vec<u64>,
    inbox_count: usize,
    inbox_sats: u64,
}

impl MockVault {
    pub fn new(start_unlocked: bool) -> Self {
        Self {
            initialized: true,
            locked: !start_unlocked,
            advisory_cap_sats: 50_000,
            coins: vec![
                4096, 2048, 2048, 1024, 1024, 512, 512, 256, 256, 128, 128, 64, 64, 32, 32, 16,
                16, 8, 8, 4, 4, 2, 2, 1, 1,
            ],
            inbox_count: 1,
            inbox_sats: 500,
        }
    }

    pub fn handle_line(&mut self, line: &str) -> Value {
        let req: Request = match serde_json::from_str(line) {
            Ok(r) => r,
            Err(e) => return json!({ "id": 0, "ok": false, "error": format!("bad request: {e}") }),
        };
        let id = req.id;
        match self.dispatch(req) {
            Ok(result) => json!({ "id": id, "ok": true, "result": result }),
            Err(e) => json!({ "id": id, "ok": false, "error": e }),
        }
    }

    fn dispatch(&mut self, req: Request) -> std::result::Result<Value, String> {
        let mint = "https://testnut.cashu.space";
        let bal: u64 = self.coins.iter().sum();

        if req.role == Role::Receive {
            if req.cmd != "accept" {
                return Err("receive role may only call 'accept'".to_string());
            }
            self.inbox_count += 1;
            self.inbox_sats += 250;
            return Ok(json!({
                "accepted": 250,
                "fee": 1,
                "keep": 249,
                "coins": [128, 64, 32, 16, 8, 2],
                "mint": mint,
                "inbox_count": self.inbox_count,
                "inbox_sats": self.inbox_sats,
            }));
        }

        match req.cmd.as_str() {
            "status" => Ok(json!({
                "initialized": self.initialized,
                "locked": self.locked,
                "inbox_count": self.inbox_count,
                "inbox_sats": self.inbox_sats,
                "mints_count": 1,
                "failed_attempts": 0,
                "wipe_after": 10,
                "locked_wait_secs": 0,
            })),
            "wordlist" => Ok(json!({ "words": seeds::wordlist().to_vec() })),
            "seeds_check" => {
                let words: Vec<String> = req
                    .args
                    .get("words")
                    .and_then(|v| v.as_array())
                    .ok_or_else(|| "missing word array 'words'".to_string())?
                    .iter()
                    .filter_map(|v| v.as_str().map(|s| s.to_string()))
                    .collect();
                let net = req.args.get("net").and_then(|v| v.as_str());
                seeds::check_words(&words, net).map_err(|e| e.to_string())
            }
            "lock" => {
                self.locked = true;
                Ok(json!({ "locked": true }))
            }
            "unlock" => {
                if req.role != Role::Trusted {
                    return Err("command 'unlock' requires a trusted screen".to_string());
                }
                self.locked = false;
                Ok(json!({ "locked": false }))
            }
            "mints_public" => Ok(json!({
                "mints": [{
                    "url": mint,
                    "name": "Testnut (Fake Bitcoin)",
                    "description": "Public Cashu test mint for development",
                    "motd": "Test sats only — no real value",
                    "version": "Nutshell/0.16.5",
                    "fee_ppk": 100,
                    "nut07": true, "nut09": true, "nut11": true, "nut12": true,
                    "keysets": 1,
                }]
            })),
            "request" => {
                let amount = req.args.get("amount").and_then(|v| v.as_u64()).unwrap_or(100);
                Ok(json!({
                    "request": "creqAp2h0dHBzOi8vdGVzdG51dC5jYXNodS5zcGFjZQ",
                    "creqb": "CREQB1MOCKTESTREQUEST000000000000000000",
                    "id": "a1b2c3d4",
                    "pubkey": "021693d45f4fdf610ae641fedb0944fb460fbb8264f21c19d2626c3da755fcbbcb",
                    "pubkey_index": 0,
                    "mint": mint,
                    "amount": amount,
                }))
            }
            _ if self.locked => Err("vault is locked".to_string()),
            "summary" => Ok(json!({
                "locked": false,
                "balance": bal,
                "out": 210,
                "inbox": self.inbox_sats,
                "inbox_count": self.inbox_count,
                "advisory_cap_sats": self.advisory_cap_sats,
                "over_cap": self.advisory_cap_sats > 0 && bal > self.advisory_cap_sats,
                "backup_verified": true,
                "mints": [{
                    "url": mint,
                    "name": "Testnut (Fake Bitcoin)",
                    "balance": bal,
                    "out": 210,
                    "inbox": self.inbox_sats,
                    "coins": self.coins,
                    "fee_ppk": 100,
                }],
            })),
            "coins" => Ok(json!({
                "mint": mint,
                "balance": bal,
                "coins": self.coins,
                "out": 210,
                "inbox": self.inbox_sats,
            })),
            "history" => Ok(json!({
                "history": [
                    {
                        "t": 1765065600, "dir": "in", "how": "ecash", "amount": 500, "fee": 1,
                        "state": "unclaimed", "id": "017bc604aaa000000000000000000000000000000000000000000000004040fda",
                        "ncoins": 4, "coins": [256, 128, 64, 52], "keysets": ["00ad268c4d1f5826"],
                        "mint": mint, "unit": "sat",
                    },
                    {
                        "t": 1765062000, "dir": "out", "how": "ecash", "amount": 210,
                        "state": "out", "id": "mock-tx-out-1", "ncoins": 4, "coins": [128, 64, 16, 2],
                        "keysets": ["00ad268c4d1f5826"], "chars": 492, "mint": mint, "unit": "sat",
                    },
                    {
                        "t": 1765054800, "dir": "in", "how": "lightning", "amount": 12286, "fee": 0,
                        "state": "done", "id": "mock-tx-in-1", "ncoins": 8,
                        "coins": [4096, 2048, 2048, 1024, 1024, 512, 512, 256],
                        "keysets": ["00ad268c4d1f5826"],
                        "quote": "01a1d3f5-7f6b-74aa-94c5-e73b88e0cb5d",
                        "invoice": "lnbc122860n1p40d3srdqqpp5ydc6j20wavncrfzrrxmrj789w47cl0hqf8yk9yydnrkee6u7eyaqsp5mock",
                        "method": "bolt11",
                        "mint": mint, "unit": "sat",
                    },
                ]
            })),
            "pay_amount_confirm" | "pay_confirm" => {
                if req.role != Role::Trusted {
                    return Err("payment requires a trusted screen".to_string());
                }
                let amount = req.args.get("amount").and_then(|v| v.as_u64()).unwrap_or_else(|| {
                    req.args
                        .get("coins")
                        .and_then(|v| v.as_array())
                        .map(|a| a.iter().filter_map(|x| x.as_u64()).sum())
                        .unwrap_or(100)
                });
                Ok(json!({
                    "id": "mock-tx-out-1",
                    "mint": mint,
                    "amount": amount,
                    "coins": [64, 32, 4],
                    "qr": "cashuBo2F0gaJhaUgAbW9jay10b2tlbg",
                    "chars": 32,
                }))
            }
            "backup_words" => {
                if req.role != Role::Trusted {
                    return Err("backup_words requires a trusted screen".to_string());
                }
                Ok(json!({
                    "words": ["half", "depart", "obvious", "quality", "work", "element", "tank", "gorilla", "view", "sugar", "picture", "humble"],
                    "verified": true,
                }))
            }
            "seeds_list" => Ok(json!({
                "items": [
                    {
                        "id": "s-73c5da0a-test",
                        "kind": "seed",
                        "label": "Practice (testnet)",
                        "net": "test",
                        "fp": "73c5da0a",
                        "nwords": 12,
                        "path": "m/84'/1'/0'",
                        "followed": {
                            "at": 1765065600,
                            "balance": 125000,
                            "pending": 0,
                            "used_count": 2,
                            "next": "tb1qmockaddr0x0003000000000000000000000000",
                            "next_index": 3,
                        },
                    },
                    {
                        "id": "w-e99b8628",
                        "kind": "watch",
                        "label": "Sparrow (watch-only)",
                        "net": "main",
                        "fp": "",
                        "path": "m/84'/0'/0'",
                        "followed": {
                            "at": 1765065600,
                            "balance": 420000,
                            "pending": 0,
                            "used_count": 3,
                            "next": "bc1qmockaddr0x0005000000000000000000000000",
                            "next_index": 5,
                        },
                    },
                ]
            })),
            "seeds_xpub" => {
                let id = req.args.get("id").and_then(|v| v.as_str()).unwrap_or("s-73c5da0a-test");
                let is_watch = id.starts_with("w-");
                let xpub = if is_watch {
                    "xpub6BosfCnifzxcFwrSzQiqu2DBVTshkCXacvNsWGYJVVhhawA7d4R5WSWGFNbi8Aw6ZRc1brxMyWMzG3DSSSSoekkudhUd9yLb6qx39T9nMdj"
                } else {
                    "tpubDC8msFGeGuwnKG9Upg7DM2b4DaRqg3CUZa5g8v2SRQ6K4NSkxUgd7HsL2XVWbVm39yBA4LAxysQAm397zwQSQoQgewGiYZqrA9DsP4zbQ1M"
                };
                let zpub = if is_watch {
                    "zpub6rFR7y4Q2AijBEqTUquhVz398htDFrtymD9xYYfG1m4wAcvPhXNfE3EfH1r1ADqtfSdVCToUG868RvUUkgDKf31mGDtKsAYz2oz2AGutZYs"
                } else {
                    "vpub5Y6cjg78GGstN3TCgYWCAHTw384J2m3b2v6fH4X2G6uP2R2bW9P5P8S1w4jX3Q2J8nL9K2V3B4N5M6Q7W8E9R0T1Y2U3I4O5P6A7S8D9F"
                };
                let body = if is_watch {
                    format!("wpkh({xpub}/<0;1>/*)")
                } else {
                    format!("wpkh([73c5da0a/84h/1h/0h]{xpub}/<0;1>/*)")
                };
                let desc = format!("{body}#{}", seeds::desc_checksum(&body));
                Ok(json!({
                    "id": id,
                    "net": if is_watch { "main" } else { "test" },
                    "fp": if is_watch { "" } else { "73c5da0a" },
                    "path": if is_watch { "m/84'/0'/0'" } else { "m/84'/1'/0'" },
                    "xpub": xpub,
                    "zpub": zpub,
                    "descriptor": desc,
                }))
            }
            "seeds_addresses" => {
                let chain = req.args.get("chain").and_then(|v| v.as_u64()).unwrap_or(0);
                let from = req.args.get("from").and_then(|v| v.as_u64()).unwrap_or(0);
                let count = req.args.get("count").and_then(|v| v.as_u64()).unwrap_or(10).min(20);
                let addrs: Vec<Value> = (from..from + count)
                    .map(|i| json!({
                        "chain": chain,
                        "i": i,
                        "path": format!("m/84'/1'/0'/{chain}/{i}"),
                        "address": format!("tb1qmockaddr{chain}x{i:04}000000000000000000000000"),
                    }))
                    .collect();
                Ok(json!({ "addresses": addrs, "chain": chain, "net": "test" }))
            }
            "seeds_followed" => {
                let id = req.args.get("id").and_then(|v| v.as_str()).unwrap_or("");
                if id.starts_with("w-") {
                    Ok(json!({
                        "at": 1765065600,
                        "balance": 420000,
                        "pending": 0,
                        "used_count": 3,
                        "used": [],
                        "next": "bc1qmockaddr0x0005000000000000000000000000",
                        "next_index": 5,
                        "explorer": "https://mempool.space/api",
                    }))
                } else {
                    Ok(json!({
                        "at": 1765065600,
                        "balance": 125000,
                        "pending": 0,
                        "used_count": 2,
                        "used": [
                            {"chain": 0, "index": 0, "address": "tb1qmockaddr0x0000000000000000000000000000", "balance": 100000, "txs": 1},
                            {"chain": 0, "index": 1, "address": "tb1qmockaddr0x0001000000000000000000000000", "balance": 25000, "txs": 1},
                        ],
                        "next": "tb1qmockaddr0x0003000000000000000000000000",
                        "next_index": 3,
                        "explorer": "https://mempool.space/testnet4/api",
                    }))
                }
            }
            "seeds_follow_start" => {
                let id = req.args.get("id").and_then(|v| v.as_str()).unwrap_or("");
                Ok(json!({ "started": true, "id": id }))
            }
            "seeds_follow_poll" => Ok(json!({
                "running": false,
                "done": true,
                "result": {
                    "at": 1765065600,
                    "balance": 125000,
                    "pending": 0,
                    "used_count": 2,
                    "used": [
                        {"chain": 0, "index": 0, "address": "tb1qmockaddr0x0000000000000000000000000000", "balance": 100000, "txs": 1},
                        {"chain": 0, "index": 1, "address": "tb1qmockaddr0x0001000000000000000000000000", "balance": 25000, "txs": 1},
                    ],
                    "next": "tb1qmockaddr0x0003000000000000000000000000",
                    "next_index": 3,
                    "explorer": "https://mempool.space/testnet4/api",
                },
            })),
            "seeds_follow" => Ok(json!({
                "at": 1765065600,
                "balance": 125000,
                "pending": 0,
                "used_count": 2,
                "used": [
                    {"chain": 0, "index": 0, "address": "tb1qmockaddr0x0000000000000000000000000000", "balance": 100000, "txs": 1},
                    {"chain": 0, "index": 1, "address": "tb1qmockaddr0x0001000000000000000000000000", "balance": 25000, "txs": 1},
                ],
                "next": "tb1qmockaddr0x0003000000000000000000000000",
                "next_index": 3,
                "explorer": "https://mempool.space/testnet4/api",
            })),
            "seeds_watch_add" => Ok(json!({ "id": "w-mock0001", "fingerprint": "00112233", "net": "test" })),
            "seeds_delete" => {
                let id = req.args.get("id").and_then(|v| v.as_str()).unwrap_or("");
                Ok(json!({ "deleted": id }))
            }
            "seeds_show_words" => {
                if req.role != Role::Trusted {
                    return Err("seeds_show_words requires a trusted screen".to_string());
                }
                Ok(json!({
                    "words": ["abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "abandon", "about"],
                }))
            }
            "seeds_generate_ephemeral" => {
                if req.role != Role::Trusted {
                    return Err("seeds_generate_ephemeral requires a trusted screen".to_string());
                }
                let mode = req.args.get("mode").and_then(|v| v.as_str()).unwrap_or("random");
                let net = req.args.get("net").and_then(|v| v.as_str()).unwrap_or("test");
                match mode {
                    "random" => {
                        let nw = req.args.get("nwords").and_then(|v| v.as_u64()).unwrap_or(12) as usize;
                        let words = seeds::random_words(nw).map_err(|e| e.to_string())?;
                        let acct = seeds::derive_account_info(&words, net).map_err(|e| e.to_string())?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "dice" => {
                        let rolls = req.args.get("rolls").and_then(|v| v.as_str()).unwrap_or("");
                        let words = seeds::dice_words(rolls).map_err(|e| e.to_string())?;
                        let acct = seeds::derive_account_info(&words, net).map_err(|e| e.to_string())?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "flips" => {
                        let bits = req.args.get("bits").and_then(|v| v.as_str()).unwrap_or("");
                        let words = seeds::flips_words(bits).map_err(|e| e.to_string())?;
                        let acct = seeds::derive_account_info(&words, net).map_err(|e| e.to_string())?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "finals" => {
                        let words: Vec<String> = req
                            .args
                            .get("words")
                            .and_then(|v| v.as_array())
                            .ok_or_else(|| "missing 'words'".to_string())?
                            .iter()
                            .filter_map(|v| v.as_str().map(|s| s.to_string()))
                            .collect();
                        let (finals, free_bits) = seeds::finals(&words).map_err(|e| e.to_string())?;
                        Ok(json!({ "finals": finals, "free_bits": free_bits }))
                    }
                    "finish" => {
                        let words: Vec<String> = req
                            .args
                            .get("words")
                            .and_then(|v| v.as_array())
                            .ok_or_else(|| "missing 'words'".to_string())?
                            .iter()
                            .filter_map(|v| v.as_str().map(|s| s.to_string()))
                            .collect();
                        let pick = req.args.get("pick").and_then(|v| v.as_str()).unwrap_or("");
                        let full = seeds::finish(&words, pick).map_err(|e| e.to_string())?;
                        let acct = seeds::derive_account_info(&full, net).map_err(|e| e.to_string())?;
                        Ok(json!({ "words": full, "account": acct, "saved": false }))
                    }
                    other => Err(format!("unknown ephemeral seed mode '{other}'")),
                }
            }
            "seeds_save_testnet" => {
                if req.role != Role::Trusted {
                    return Err("seeds_save_testnet requires a trusted screen".to_string());
                }
                Ok(json!({ "id": "s-mock-new", "fingerprint": "11223344", "net": "test" }))
            }
            "mint_info" => Ok(json!({
                "mint": mint,
                "name": "Testnut (Fake Bitcoin)",
                "description": "Public Cashu test mint for development",
                "motd": "Test sats only — no real value",
                "version": "Nutshell/0.16.5",
                "fee_ppk": 100,
                "nut07": true,
                "nut09": true,
                "nut11": true,
                "nut12": true,
                "keysets": 1,
            })),
            "mint_quote_create" => {
                let amount = req.args.get("amount").and_then(|v| v.as_u64()).unwrap_or(1000);
                let would_exceed = self.advisory_cap_sats > 0
                    && bal.saturating_add(amount) > self.advisory_cap_sats;
                Ok(json!({
                    "mint": mint,
                    "quote": "mock-quote-001",
                    "invoice": format!("lntb{amount}0n1pmockinvoice000000000000000000000000000000000000000000000"),
                    "amount": amount,
                    "advisory_over_cap": would_exceed,
                    "advisory_cap_sats": self.advisory_cap_sats,
                }))
            }
            "mint_quote_check" => Ok(json!({ "quote": "mock-quote-001", "state": "PAID", "paid": true })),
            "mint_quote_mint" => {
                self.coins.push(1000);
                Ok(json!({ "minted": 1000, "coins": [512, 256, 128, 64, 32, 8] }))
            }
            "receive_online" => {
                self.coins.push(100);
                Ok(json!({ "received": 100 }))
            }
            "claim" => {
                let got = self.inbox_sats;
                self.inbox_count = 0;
                self.inbox_sats = 0;
                Ok(json!({ "claimed": got, "left": 0, "inbox_count": 0 }))
            }
            "settle" => Ok(json!({ "redeemed": 0, "out": 210 })),
            "tidy" => {
                let got = self.inbox_sats;
                self.inbox_count = 0;
                self.inbox_sats = 0;
                Ok(json!({
                    "mint": mint,
                    "claimed": got,
                    "redeemed": 0,
                    "out": 210,
                    "restocked": false,
                    "inbox": 0,
                    "balance": bal,
                    "coins": self.coins,
                    "over_cap": self.advisory_cap_sats > 0 && bal > self.advisory_cap_sats,
                }))
            }
            "restock" => Ok(json!({
                "mint": mint,
                "balance": bal,
                "coins": self.coins,
            })),
            "takeback" => Ok(json!({ "back": 210 })),
            "pending_qr" => {
                if req.role != Role::Trusted {
                    return Err("pending_qr requires a trusted screen".to_string());
                }
                Ok(json!({
                    "id": "mock-tx-out-1",
                    "mint": mint,
                    "amount": 210,
                    "qr": "cashuBo2F0gaJhaUgAbW9jay1wZW5kaW5n",
                    "chars": 35,
                }))
            }
            "add_mint_confirm" => {
                if req.role != Role::Trusted {
                    return Err("add_mint_confirm requires a trusted screen".to_string());
                }
                let url = req.args.get("url").and_then(|v| v.as_str()).unwrap_or(mint);
                Ok(json!({ "url": url, "name": "Test Mint", "fee_ppk": 100, "keysets": 1 }))
            }
            "remove_mint_confirm" => {
                if req.role != Role::Trusted {
                    return Err("remove_mint_confirm requires a trusted screen".to_string());
                }
                let url = req.args.get("url").and_then(|v| v.as_str()).unwrap_or(mint);
                Ok(json!({ "removed": url }))
            }
            "restore_mints" => {
                if req.role != Role::Trusted {
                    return Err("restore_mints requires a trusted screen".to_string());
                }
                Ok(json!({ "restored": 0 }))
            }
            "backup_verified" => {
                if req.role != Role::Trusted {
                    return Err("backup_verified requires a trusted screen".to_string());
                }
                Ok(json!({ "backup_verified": true, "wipe_after": 10 }))
            }
            "change_passphrase" | "wipe_vault" => {
                if req.role != Role::Trusted {
                    return Err("requires a trusted screen".to_string());
                }
                Ok(json!({ "ok": true }))
            }
            "set_advisory_cap" => {
                let cap = req.args.get("cap_sats").and_then(|v| v.as_u64()).unwrap_or(50_000);
                self.advisory_cap_sats = cap;
                Ok(json!({ "advisory_cap_sats": cap }))
            }
            other => Err(format!("mock: unsupported command '{other}'")),
        }
    }
}
