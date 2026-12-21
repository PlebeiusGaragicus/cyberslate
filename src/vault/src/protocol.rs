//! Role-enforced JSON-line IPC dispatcher for cyberslate-vault.
//!
//! Request format (one JSON line on stdin):
//!   {"id": 1, "role": "app"|"trusted"|"receive", "cmd": "...", "args": {...}}
//! Response format (one JSON line on stdout):
//!   {"id": 1, "ok": true, "result": {...}}
//!   {"id": 1, "ok": false, "error": "..."}
//!
//! `cyberslate` constructs the `"role"` field itself; the Python app can never elevate its role.

use std::fs;
use std::path::PathBuf;
use std::time::{Duration, Instant};

use anyhow::{anyhow, bail, Result};
use bip39::Mnemonic;
use cdk::nuts::ProofsMethods;
use serde::Deserialize;
use serde_json::{json, Value};
use zeroize::Zeroizing;

use crate::crypto::{
    backoff_secs, create_vault, normalize_passphrase, open_vault, secure_wipe_file,
    write_atomic_0600, EncryptedVault,
};
use crate::seeds;
use crate::state::{
    PublicState, SecretState, VaultBundle, DEFAULT_WIPE_AFTER_VERIFIED,
};
use crate::wallet::{
    build_payment_request, check_locked_offline, now_secs, refill_p2pk_pool, UnlockedWallet,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Role {
    App,
    Trusted,
    Receive,
}

#[derive(Debug, Deserialize)]
pub struct Request {
    #[serde(default)]
    pub id: u64,
    pub role: Role,
    pub cmd: String,
    #[serde(default)]
    pub args: Value,
}

struct UnlockedSession {
    enc: EncryptedVault,
    secrets: SecretState,
    wallet: UnlockedWallet,
    last_activity: Instant,
    follow_job: Option<seeds::FollowJob>,
}

pub struct VaultServer {
    data_dir: PathBuf,
    work_dir: PathBuf,
    public: PublicState,
    unlocked: Option<UnlockedSession>,
    idle_timeout: Duration,
}

impl VaultServer {
    pub fn new(data_dir: PathBuf, work_dir: PathBuf) -> Result<Self> {
        fs::create_dir_all(&data_dir)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let _ = fs::set_permissions(&data_dir, fs::Permissions::from_mode(0o700));
        }
        let public = PublicState::load(&data_dir.join("public.json"));
        let idle_secs = std::env::var("CS_VAULT_IDLE_SECS")
            .ok()
            .and_then(|s| s.parse::<u64>().ok())
            .unwrap_or(300);
        Ok(Self {
            data_dir,
            work_dir,
            public,
            unlocked: None,
            idle_timeout: Duration::from_secs(idle_secs),
        })
    }

    fn vault_path(&self) -> PathBuf {
        self.data_dir.join("vault.enc")
    }

    fn public_path(&self) -> PathBuf {
        self.data_dir.join("public.json")
    }

    pub fn is_initialized(&self) -> bool {
        self.vault_path().exists()
    }

    #[cfg(test)]
    pub fn is_unlocked(&self) -> bool {
        self.unlocked.is_some()
    }

    pub fn time_until_idle_lock(&self) -> Option<Duration> {
        if self.idle_timeout.is_zero() {
            return None;
        }
        self.unlocked
            .as_ref()
            .map(|s| self.idle_timeout.saturating_sub(s.last_activity.elapsed()))
    }

    pub fn check_idle_lock(&mut self) -> bool {
        if let Some(ref s) = self.unlocked {
            if !self.idle_timeout.is_zero() && s.last_activity.elapsed() >= self.idle_timeout {
                let _ = self.lock_now();
                return true;
            }
        }
        false
    }

    fn save_public(&self) -> Result<()> {
        self.public.save(&self.public_path())
    }

    fn persist_unlocked(&mut self) -> Result<()> {
        let vp = self.vault_path();
        if let Some(ref mut sess) = self.unlocked {
            let redb_bytes = sess.wallet.read_redb_bytes()?;
            let bundle = VaultBundle {
                secrets: sess.secrets.clone(),
                redb_bytes,
            };
            let pt = Zeroizing::new(serde_json::to_vec(&bundle)?);
            let blob = sess.enc.seal(&pt)?;
            write_atomic_0600(&vp, &blob)?;
        }
        self.save_public()?;
        Ok(())
    }

    pub fn lock_now(&mut self) -> Result<()> {
        if self.unlocked.is_some() {
            let _ = self.persist_unlocked();
            if let Some(sess) = self.unlocked.take() {
                let redb = sess.wallet.redb_path.clone();
                drop(sess);
                secure_wipe_file(&redb);
            }
        }
        Ok(())
    }

    pub async fn handle_line(&mut self, line: &str) -> Value {
        let req: Request = match serde_json::from_str(line) {
            Ok(r) => r,
            Err(e) => return json!({ "id": 0, "ok": false, "error": format!("bad request: {e}") }),
        };
        let id = req.id;
        match self.dispatch(req).await {
            Ok(result) => json!({ "id": id, "ok": true, "result": result }),
            Err(e) => json!({ "id": id, "ok": false, "error": format!("{e:#}") }),
        }
    }

    fn status_json(&self) -> Value {
        let now = now_secs();
        let wait = self.public.locked_until.saturating_sub(now);
        json!({
            "initialized": self.is_initialized(),
            "locked": self.unlocked.is_none(),
            "inbox_count": self.public.inbox.len(),
            "inbox_sats": self.public.inbox_total(),
            "mints_count": self.public.mints.len(),
            "failed_attempts": self.public.failed_attempts,
            "wipe_after": self.public.wipe_after,
            "locked_wait_secs": wait,
        })
    }

    fn mints_public_json(&self) -> Value {
        let list: Vec<Value> = self
            .public
            .mints
            .values()
            .map(|m| {
                json!({
                    "url": m.url,
                    "name": m.name,
                    "description": m.description,
                    "motd": m.motd,
                    "version": m.version,
                    "fee_ppk": m.fee_ppk,
                    "nut07": m.nut07,
                    "nut09": m.nut09,
                    "nut11": m.nut11,
                    "nut12": m.nut12,
                    "keysets": m.keysets.len(),
                })
            })
            .collect();
        json!({ "mints": list })
    }

    fn require_trusted(role: Role, cmd: &str) -> Result<()> {
        if role != Role::Trusted {
            bail!("command '{cmd}' requires a trusted screen");
        }
        Ok(())
    }

    fn str_arg<'a>(args: &'a Value, key: &str) -> Result<&'a str> {
        args.get(key)
            .and_then(|v| v.as_str())
            .ok_or_else(|| anyhow!("missing string argument '{key}'"))
    }

    fn u64_arg(args: &Value, key: &str) -> Result<u64> {
        args.get(key)
            .and_then(|v| v.as_u64())
            .ok_or_else(|| anyhow!("missing integer argument '{key}'"))
    }

    fn words_arg(args: &Value, key: &str) -> Result<Vec<String>> {
        let arr = args
            .get(key)
            .and_then(|v| v.as_array())
            .ok_or_else(|| anyhow!("missing word array '{key}'"))?;
        let mut out = Vec::with_capacity(arr.len());
        for v in arr {
            let s = v
                .as_str()
                .ok_or_else(|| anyhow!("non-string element in '{key}'"))?;
            out.push(s.to_string());
        }
        Ok(out)
    }

    async fn dispatch(&mut self, req: Request) -> Result<Value> {
        self.check_idle_lock();

        // `receive` role (the nobody HTTP receive page) can ONLY call `accept`.
        if req.role == Role::Receive {
            if req.cmd != "accept" {
                bail!("receive role may only call 'accept'");
            }
            return self.cmd_accept(&req.args).await;
        }

        // Touch idle timer whenever already unlocked.
        if let Some(ref mut sess) = self.unlocked {
            sess.last_activity = Instant::now();
        }

        match req.cmd.as_str() {
            // ---- Commands allowed while locked OR unlocked (App or Trusted) ----
            "status" => Ok(self.status_json()),
            "mints_public" => Ok(self.mints_public_json()),
            "wordlist" => Ok(json!({ "words": seeds::wordlist().to_vec() })),
            "lock" => {
                self.lock_now()?;
                Ok(self.status_json())
            }
            "request" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let amount = Self::u64_arg(&req.args, "amount")?;
                let url = Self::str_arg(&req.args, "url")?;
                let out = build_payment_request(&mut self.public, mint, amount, url)?;
                self.save_public()?;
                Ok(out)
            }
            "accept" => self.cmd_accept(&req.args).await,
            "seeds_check" => {
                let words = Self::words_arg(&req.args, "words")?;
                let net = req.args.get("net").and_then(|v| v.as_str());
                seeds::check_words(&words, net)
            }

            // ---- Trusted-only commands allowed even while locked ----
            "init" | "restore_init" => {
                Self::require_trusted(req.role, &req.cmd)?;
                if self.is_initialized() {
                    bail!("vault is already initialized");
                }
                let pass_words = Self::words_arg(&req.args, "passphrase_words")?;
                let extra = req.args.get("passphrase_extra").and_then(|v| v.as_str());
                let pass = normalize_passphrase(&pass_words, extra, true)?;

                let wallet_mnemonic = Zeroizing::new(if req.cmd == "restore_init" {
                    let seed_words = Self::words_arg(&req.args, "seed_words")?;
                    let m = seeds::parse_mnemonic(&seed_words)?;
                    m.to_string()
                } else if let Some(arr) = req.args.get("seed_words").and_then(|v| v.as_array()) {
                    let sw: Vec<String> = arr
                        .iter()
                        .filter_map(|v| v.as_str().map(|s| s.to_string()))
                        .collect();
                    seeds::parse_mnemonic(&sw)?.to_string()
                } else {
                    Mnemonic::generate(12)?.to_string()
                });

                let mut secrets = SecretState::new((*wallet_mnemonic).clone());
                if req.cmd == "restore_init" {
                    secrets.backup_verified = true;
                }
                let m = Mnemonic::parse(wallet_mnemonic.as_str())?;
                let seed_bytes = Zeroizing::new(m.to_seed_normalized(""));
                self.public = PublicState::default();
                if secrets.backup_verified {
                    self.public.wipe_after = DEFAULT_WIPE_AFTER_VERIFIED;
                }
                refill_p2pk_pool(&seed_bytes, &mut secrets, &mut self.public)?;

                let wallet =
                    UnlockedWallet::open(&self.work_dir, &secrets, &self.public, &[]).await?;
                let redb_bytes = wallet.read_redb_bytes()?;
                let bundle = VaultBundle {
                    secrets: secrets.clone(),
                    redb_bytes,
                };
                let pt = Zeroizing::new(serde_json::to_vec(&bundle)?);
                let (enc, blob) = create_vault(&pass, &pt)?;
                write_atomic_0600(&self.vault_path(), &blob)?;
                self.save_public()?;

                self.unlocked = Some(UnlockedSession {
                    enc,
                    secrets,
                    wallet,
                    last_activity: Instant::now(),
                    follow_job: None,
                });
                let backup_words: Vec<String> =
                    wallet_mnemonic.split_whitespace().map(|s| s.to_string()).collect();
                Ok(json!({
                    "initialized": true,
                    "locked": false,
                    "words": backup_words,
                }))
            }
            "unlock" => {
                Self::require_trusted(req.role, "unlock")?;
                if !self.is_initialized() {
                    bail!("vault is not initialized");
                }
                let now = now_secs();
                if now < self.public.locked_until {
                    let wait = self.public.locked_until - now;
                    bail!("too many wrong passphrases; wait {wait} s");
                }
                let pass_words = Self::words_arg(&req.args, "passphrase_words")?;
                let extra = req.args.get("passphrase_extra").and_then(|v| v.as_str());
                let pass = normalize_passphrase(&pass_words, extra, false)?;
                let blob = fs::read(self.vault_path())?;
                match open_vault(&blob, &pass) {
                    Ok((enc, pt)) => {
                        let bundle: VaultBundle = serde_json::from_slice(&pt)?;
                        let mut secrets = bundle.secrets.clone();
                        let wallet = UnlockedWallet::open(
                            &self.work_dir,
                            &secrets,
                            &self.public,
                            &bundle.redb_bytes,
                        )
                        .await?;
                        self.public.failed_attempts = 0;
                        self.public.locked_until = 0;
                        let prev_idx = secrets.next_p2pk_index;
                        refill_p2pk_pool(&wallet.seed, &mut secrets, &mut self.public)?;
                        self.unlocked = Some(UnlockedSession {
                            enc,
                            secrets,
                            wallet,
                            last_activity: Instant::now(),
                            follow_job: None,
                        });
                        if self.unlocked.as_ref().unwrap().secrets.next_p2pk_index != prev_idx {
                            self.persist_unlocked()?;
                        } else {
                            self.save_public()?;
                        }
                        Ok(self.status_json())
                    }
                    Err(_) => {
                        self.public.failed_attempts = self.public.failed_attempts.saturating_add(1);
                        let delay = backoff_secs(self.public.failed_attempts);
                        self.public.locked_until = now.saturating_add(delay);
                        if self.public.wipe_after > 0
                            && self.public.failed_attempts >= self.public.wipe_after
                        {
                            secure_wipe_file(&self.vault_path());
                            self.public = PublicState::default();
                            let _ = self.save_public();
                            bail!("vault wiped after {} wrong passphrases", DEFAULT_WIPE_AFTER_VERIFIED);
                        }
                        let _ = self.save_public();
                        bail!(
                            "wrong passphrase (attempt {}{})",
                            self.public.failed_attempts,
                            if delay > 0 {
                                format!(", wait {delay} s")
                            } else {
                                String::new()
                            }
                        );
                    }
                }
            }
            "seeds_generate_ephemeral" => {
                // Trusted screen ONLY: generates 12/24 words (random, dice, flips, finals, finish)
                // and optional mainnet/testnet xpub preview WITHOUT saving anything to disk.
                Self::require_trusted(req.role, "seeds_generate_ephemeral")?;
                let mode = Self::str_arg(&req.args, "mode")?;
                let net = req.args.get("net").and_then(|v| v.as_str()).unwrap_or("test");
                match mode {
                    "random" => {
                        let nw = req.args.get("nwords").and_then(|v| v.as_u64()).unwrap_or(12) as usize;
                        let words = seeds::random_words(nw)?;
                        let acct = seeds::derive_account_info(&words, net)?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "dice" => {
                        let rolls = Self::str_arg(&req.args, "rolls")?;
                        let words = seeds::dice_words(rolls)?;
                        let acct = seeds::derive_account_info(&words, net)?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "flips" => {
                        let bits = Self::str_arg(&req.args, "bits")?;
                        let words = seeds::flips_words(bits)?;
                        let acct = seeds::derive_account_info(&words, net)?;
                        Ok(json!({ "words": words, "account": acct, "saved": false }))
                    }
                    "finals" => {
                        let words = Self::words_arg(&req.args, "words")?;
                        let (finals, free_bits) = seeds::finals(&words)?;
                        Ok(json!({ "finals": finals, "free_bits": free_bits }))
                    }
                    "finish" => {
                        let words = Self::words_arg(&req.args, "words")?;
                        let pick = Self::str_arg(&req.args, "pick")?;
                        let full = seeds::finish(&words, pick)?;
                        let acct = seeds::derive_account_info(&full, net)?;
                        Ok(json!({ "words": full, "account": acct, "saved": false }))
                    }
                    _ => bail!("unknown ephemeral seed mode '{mode}'"),
                }
            }

            // ---- Everything below requires the vault to be UNLOCKED ----
            _ => {
                if self.unlocked.is_none() {
                    bail!("vault is locked");
                }
                self.dispatch_unlocked(req).await
            }
        }
    }

    async fn cmd_accept(&mut self, args: &Value) -> Result<Value> {
        let raw = Self::str_arg(args, "payload")?;
        let held = if let Some(ref sess) = self.unlocked {
            Some(sess.wallet.all_held_secrets().await)
        } else {
            None
        };
        let entry = check_locked_offline(&self.public, held.as_ref(), raw.as_bytes())?;
        let res = json!({
            "accepted": entry.amount,
            "fee": entry.fee,
            "keep": entry.keep,
            "coins": entry.coins,
            "mint": entry.mint_url,
            "inbox_count": self.public.inbox.len() + 1,
            "inbox_sats": self.public.inbox_total() + entry.amount,
        });
        self.public.inbox.push(entry);
        self.save_public()?;
        Ok(res)
    }

    async fn dispatch_unlocked(&mut self, req: Request) -> Result<Value> {
        let mut persist = false;
        let out = match req.cmd.as_str() {
            // ---- App-accessible unlocked commands (no secrets returned) ----
            "summary" => {
                let s = self.unlocked.as_ref().unwrap();
                s.wallet.summary(&s.secrets, &self.public).await?
            }
            "coins" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let s = self.unlocked.as_ref().unwrap();
                s.wallet.coins(mint, &self.public).await?
            }
            "history" => {
                let mint = req.args.get("mint").and_then(|v| v.as_str());
                let limit = req.args.get("limit").and_then(|v| v.as_u64()).unwrap_or(60) as usize;
                let s = self.unlocked.as_ref().unwrap();
                s.wallet.history(mint, limit, &s.secrets, &self.public).await?
            }
            "mint_info" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let cached = self
                    .public
                    .mints
                    .get(mint)
                    .ok_or_else(|| anyhow!("unknown mint {mint}"))?;
                json!({
                    "mint": cached.url,
                    "name": cached.name,
                    "description": cached.description,
                    "motd": cached.motd,
                    "version": cached.version,
                    "fee_ppk": cached.fee_ppk,
                    "nut07": cached.nut07,
                    "nut09": cached.nut09,
                    "nut11": cached.nut11,
                    "nut12": cached.nut12,
                    "keysets": cached.keysets.len(),
                })
            }
            "claim" => {
                let mint = req.args.get("mint").and_then(|v| v.as_str());
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.claim_inbox(mint, &s.secrets, &mut self.public).await?;
                persist = true;
                r
            }
            "settle" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let s = self.unlocked.as_ref().unwrap();
                let (redeemed, out) = s.wallet.settle(mint).await?;
                persist = true;
                json!({ "redeemed": redeemed, "out": out })
            }
            "restock" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.restock(mint).await?;
                persist = true;
                r
            }
            "tidy" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.tidy(mint, &s.secrets, &mut self.public).await?;
                persist = true;
                r
            }
            "mint_quote_create" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let amount = Self::u64_arg(&req.args, "amount")?;
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.mint_quote_create(mint, amount, &s.secrets).await?;
                persist = true;
                r
            }
            "mint_quote_check" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let quote = Self::str_arg(&req.args, "quote")?;
                let s = self.unlocked.as_ref().unwrap();
                s.wallet.mint_quote_check(mint, quote).await?
            }
            "mint_quote_mint" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let quote = Self::str_arg(&req.args, "quote")?;
                let wait = req.args.get("wait_secs").and_then(|v| v.as_u64()).unwrap_or(0);
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.mint_quote_mint(mint, quote, wait).await?;
                persist = true;
                r
            }
            "receive_online" => {
                let mint = req.args.get("mint").and_then(|v| v.as_str()).unwrap_or("");
                let token = Self::str_arg(&req.args, "token")?;
                let s = self.unlocked.as_ref().unwrap();
                let r = s
                    .wallet
                    .receive_online(mint, token, &s.secrets, &mut self.public)
                    .await?;
                persist = true;
                r
            }
            "takeback" => {
                let mint = Self::str_arg(&req.args, "mint")?;
                let tx_id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_mut().unwrap();
                let r = s.wallet.takeback(mint, tx_id, &mut s.secrets).await?;
                persist = true;
                r
            }
            "set_advisory_cap" => {
                let cap = Self::u64_arg(&req.args, "cap_sats")?;
                let s = self.unlocked.as_mut().unwrap();
                s.secrets.advisory_cap_sats = cap;
                persist = true;
                json!({ "advisory_cap_sats": cap })
            }
            "seeds_list" => {
                let s = self.unlocked.as_ref().unwrap();
                seeds::list_items(&s.secrets)
            }
            "seeds_xpub" => {
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_ref().unwrap();
                seeds::get_xpub(&s.secrets, id)?
            }
            "seeds_addresses" => {
                let id = Self::str_arg(&req.args, "id")?;
                let chain = req.args.get("chain").and_then(|v| v.as_u64()).unwrap_or(0) as u32;
                let from = req.args.get("from").and_then(|v| v.as_u64()).unwrap_or(0) as u32;
                let count = req.args.get("count").and_then(|v| v.as_u64()).unwrap_or(10) as u32;
                let s = self.unlocked.as_ref().unwrap();
                seeds::derive_addresses(&s.secrets, id, chain, from, count)?
            }
            "seeds_watch_add" => {
                let label = req.args.get("label").and_then(|v| v.as_str()).unwrap_or("");
                let xpub = Self::str_arg(&req.args, "xpub")?;
                let s = self.unlocked.as_mut().unwrap();
                let r = seeds::add_watch_xpub(&mut s.secrets, label, xpub)?;
                persist = true;
                r
            }
            "seeds_followed" => {
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_ref().unwrap();
                seeds::get_followed(&s.secrets, id)?
            }
            "seeds_follow_start" => {
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_mut().unwrap();
                s.follow_job = None;
                let job = seeds::start_follow_job(&s.secrets, id)?;
                s.follow_job = Some(job);
                json!({ "started": true, "id": id })
            }
            "seeds_follow_poll" => {
                let want_id = req.args.get("id").and_then(|v| v.as_str());
                let s = self.unlocked.as_mut().unwrap();
                let mut finished_ok: Option<(String, crate::state::FollowCache)> = None;
                let mut finished_err: Option<String> = None;
                let mut running_snap: Option<(u32, u32, u32)> = None;
                if let Some(ref job) = s.follow_job {
                    if want_id.is_none() || want_id == Some(job.id.as_str()) {
                        if let Ok(mut g) = job.state.lock() {
                            if g.running {
                                running_snap = Some((g.asked, g.chain, g.index));
                            } else if let Some(cache) = g.result.take() {
                                finished_ok = Some((job.id.clone(), cache));
                            } else if let Some(err) = g.error.take() {
                                finished_err = Some(err);
                            }
                        }
                    }
                }
                if let Some((asked, chain, idx)) = running_snap {
                    json!({ "running": true, "progress": asked, "chain": chain, "i": idx })
                } else if let Some((jid, cache)) = finished_ok {
                    s.follow_job = None;
                    seeds::store_follow(&mut s.secrets, &jid, cache.clone());
                    persist = true;
                    json!({ "running": false, "done": true, "result": seeds::follow_summary_json(&cache) })
                } else if let Some(err) = finished_err {
                    s.follow_job = None;
                    bail!("{err}");
                } else {
                    json!({ "running": false, "done": false })
                }
            }
            "seeds_follow" => {
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_mut().unwrap();
                let cache = seeds::follow_item(&mut s.secrets, id).await?;
                persist = true;
                seeds::follow_summary_json(&cache)
            }
            "seeds_delete" => {
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_mut().unwrap();
                let r = seeds::delete_item(&mut s.secrets, id)?;
                persist = true;
                r
            }

            // ---- TRUSTED-SCREEN-ONLY unlocked commands ----
            "pay_confirm" => {
                Self::require_trusted(req.role, "pay_confirm")?;
                let mint = Self::str_arg(&req.args, "mint")?;
                let arr = req
                    .args
                    .get("coins")
                    .and_then(|v| v.as_array())
                    .ok_or_else(|| anyhow!("missing 'coins' array"))?;
                let want: Vec<u64> = arr
                    .iter()
                    .map(|v| v.as_u64().ok_or_else(|| anyhow!("bad coin amount")))
                    .collect::<Result<_>>()?;
                let s = self.unlocked.as_mut().unwrap();
                let r = s.wallet.pay_exact(mint, &want, &mut s.secrets).await?;
                persist = true;
                r
            }
            "pay_amount_confirm" => {
                Self::require_trusted(req.role, "pay_amount_confirm")?;
                let mint = Self::str_arg(&req.args, "mint")?;
                let amount = Self::u64_arg(&req.args, "amount")?;
                let s = self.unlocked.as_mut().unwrap();
                let r = s.wallet.pay_amount(mint, amount, &mut s.secrets).await?;
                persist = true;
                r
            }
            "pending_qr" => {
                Self::require_trusted(req.role, "pending_qr")?;
                let mint = Self::str_arg(&req.args, "mint")?;
                let tx_id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_ref().unwrap();
                s.wallet.pending_qr(mint, tx_id, &s.secrets).await?
            }
            "add_mint_confirm" => {
                Self::require_trusted(req.role, "add_mint_confirm")?;
                let url = Self::str_arg(&req.args, "url")?;
                let s = self.unlocked.as_ref().unwrap();
                let cached = s.wallet.add_and_verify_mint(url, &mut self.public).await?;
                persist = true;
                json!({
                    "url": cached.url,
                    "name": cached.name,
                    "fee_ppk": cached.fee_ppk,
                    "keysets": cached.keysets.len(),
                })
            }
            "remove_mint_confirm" => {
                Self::require_trusted(req.role, "remove_mint_confirm")?;
                let url = Self::str_arg(&req.args, "url")?;
                let force = req.args.get("force").and_then(|v| v.as_bool()).unwrap_or(false);
                if !force {
                    let inbox_sats: u64 = self
                        .public
                        .inbox
                        .iter()
                        .filter(|e| e.mint_url == url)
                        .map(|e| e.amount)
                        .sum();
                    if inbox_sats > 0 {
                        bail!("mint has {inbox_sats} sat unclaimed in inbox (claim first or pass force=true)");
                    }
                    let s = self.unlocked.as_ref().unwrap();
                    let w = s.wallet.wallet_for(url).await?;
                    let bal = u64::from(w.get_unspent_proofs().await?.total_amount()?);
                    if bal > 0 {
                        bail!("mint still holds {bal} sat (sweep first or pass force=true)");
                    }
                    let out = u64::from(w.get_pending_spent_proofs().await?.total_amount()?);
                    if out > 0 {
                        bail!("mint has {out} sat pending outgoing pickup (settle or take back first, or pass force=true)");
                    }
                }
                self.public.mints.remove(url);
                persist = true;
                json!({ "removed": url })
            }
            "backup_words" => {
                Self::require_trusted(req.role, "backup_words")?;
                let s = self.unlocked.as_ref().unwrap();
                let words: Vec<&str> = s.secrets.wallet_mnemonic.split_whitespace().collect();
                json!({ "words": words, "verified": s.secrets.backup_verified })
            }
            "backup_verified" => {
                Self::require_trusted(req.role, "backup_verified")?;
                let s = self.unlocked.as_mut().unwrap();
                s.secrets.backup_verified = true;
                self.public.wipe_after = DEFAULT_WIPE_AFTER_VERIFIED;
                persist = true;
                json!({ "backup_verified": true, "wipe_after": self.public.wipe_after })
            }
            "change_passphrase" => {
                Self::require_trusted(req.role, "change_passphrase")?;
                let new_words = Self::words_arg(&req.args, "passphrase_words")?;
                let extra = req.args.get("passphrase_extra").and_then(|v| v.as_str());
                let pass = normalize_passphrase(&new_words, extra, true)?;
                let s = self.unlocked.as_mut().unwrap();
                s.enc.rewrap(&pass)?;
                persist = true;
                json!({ "changed": true })
            }
            "restore_mints" => {
                Self::require_trusted(req.role, "restore_mints")?;
                let mint = req.args.get("mint").and_then(|v| v.as_str());
                let s = self.unlocked.as_ref().unwrap();
                let r = s.wallet.restore_mints(mint, &self.public).await?;
                persist = true;
                r
            }
            "seeds_save_testnet" => {
                Self::require_trusted(req.role, "seeds_save_testnet")?;
                let label = req.args.get("label").and_then(|v| v.as_str()).unwrap_or("");
                let net = req.args.get("net").and_then(|v| v.as_str()).unwrap_or("test");
                let words = Self::words_arg(&req.args, "words")?;
                let s = self.unlocked.as_mut().unwrap();
                let r = seeds::save_testnet_seed(&mut s.secrets, label, net, &words)?;
                persist = true;
                r
            }
            "seeds_show_words" => {
                Self::require_trusted(req.role, "seeds_show_words")?;
                let id = Self::str_arg(&req.args, "id")?;
                let s = self.unlocked.as_ref().unwrap();
                seeds::get_words(&s.secrets, id)?
            }
            "wipe_vault" => {
                Self::require_trusted(req.role, "wipe_vault")?;
                self.lock_now()?;
                secure_wipe_file(&self.vault_path());
                self.public = PublicState::default();
                let _ = self.save_public();
                return Ok(json!({ "wiped": true }));
            }
            other => bail!("unknown command '{other}'"),
        };

        if persist {
            self.persist_unlocked()?;
        }
        Ok(out)
    }

    /// Test helper: directly register a CachedMint into `public.json` (used in offline receive refusal tests).
    #[cfg(test)]
    pub fn test_insert_cached_mint(&mut self, mint: crate::state::CachedMint) {
        self.public.mints.insert(mint.url.clone(), mint);
        let _ = self.save_public();
    }

    #[cfg(test)]
    pub fn test_public(&self) -> &PublicState {
        &self.public
    }

    #[cfg(test)]
    pub fn test_public_mut(&mut self) -> &mut PublicState {
        &mut self.public
    }
}

impl Drop for VaultServer {
    fn drop(&mut self) {
        let _ = self.lock_now();
    }
}
