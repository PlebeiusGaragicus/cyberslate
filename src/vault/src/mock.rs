//! Deterministic mock vault (`rossini-vault --mock`) for Mac screenshots, tap tests, and user guides.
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
                    {"t": 1765065600, "dir": "in", "how": "ecash", "amount": 500, "fee": 1, "state": "unclaimed", "ncoins": 4, "mint": mint, "unit": "sat"},
                    {"t": 1765062000, "dir": "out", "how": "ecash", "amount": 210, "state": "out", "id": "mock-tx-out-1", "ncoins": 4, "coins": [128, 64, 16, 2], "mint": mint, "unit": "sat"},
                    {"t": 1765054800, "dir": "in", "how": "lightning", "amount": 12286, "fee": 0, "state": "done", "id": "mock-tx-in-1", "ncoins": 25, "mint": mint, "unit": "sat"},
                ]
            })),
            "pay_amount_confirm" | "pay_confirm" => {
                if req.role != Role::Trusted {
                    return Err("payment requires a trusted screen".to_string());
                }
                let amount = req.args.get("amount").and_then(|v| v.as_u64()).unwrap_or(100);
                Ok(json!({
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
                    {"id": "s-73c5da0a-test", "kind": "seed", "label": "Practice (testnet)", "net": "test", "fp": "73c5da0a", "nwords": 12, "path": "m/84'/1'/0'"},
                    {"id": "w-e99b8628", "kind": "watch", "label": "Sparrow (watch-only)", "net": "test", "fp": "e99b8628", "path": "m/84'/1'/0'"},
                ]
            })),
            "set_advisory_cap" => {
                let cap = req.args.get("cap_sats").and_then(|v| v.as_u64()).unwrap_or(50_000);
                self.advisory_cap_sats = cap;
                Ok(json!({ "advisory_cap_sats": cap }))
            }
            other => Err(format!("mock: unsupported command '{other}'")),
        }
    }
}
