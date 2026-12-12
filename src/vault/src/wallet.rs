//! Cashu ecash wallet engine built on CDK v0.18.3 (`WalletRepository` + pure-Rust `cdk-redb`).
//!
//! Security properties enforced here:
//! - Mint capability gate requires NUT-11 (P2PK), NUT-12 (DLEQ), NUT-07 (state), NUT-09 (restore),
//!   and verifies every keyset ID against its keys (`KeySet::verify_id`).
//! - Deterministic NUT-13 P2PK lock keys (`m/129373'/10'/0'/0'/i`) derived from the wallet seed;
//!   a pool of unused *public* keys lives in `public.json` so a locked vault can issue payment requests
//!   and verify incoming coins offline.
//! - Offline receive (`check_locked_offline`) verifies mint allowlist, mint NUT-11/12 support,
//!   cached keyset + amount key, DLEQ signature, exact P2PK lock to our pubkey (no refund keys, no
//!   locktime, no extra pubkeys, num_sigs == 1), coin count <= 64, payload <= 64 KB, and replay rejection.

use std::collections::{BTreeMap, HashSet};
use std::path::Path;
use std::str::FromStr;
use std::sync::Arc;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use anyhow::{anyhow, bail, Result};
use bip39::Mnemonic;
use bitcoin::bip32::{ChildNumber, DerivationPath, Xpriv};
use bitcoin::Network;
use cdk::amount::{Amount, SplitTarget};
use cdk::mint_url::MintUrl;
use cdk::nuts::nut10::Kind;
use cdk::nuts::nut18::{
    Nut10SecretRequest, PaymentRequest, PaymentRequestPayload, Transport, TransportType,
};
use cdk::cdk_database::WalletDatabase;
use cdk::nuts::{
    CurrencyUnit, KeySet, KeySetInfo, MintInfo, MintQuoteState, PaymentMethod, Proofs,
    ProofsMethods, PublicKey, SecretKey, SpendingConditions, State, Token,
};
use cdk::wallet::types::{
    KeysetLoadPolicy, TransactionDirection, TransactionId, TransactionStatus, WalletSagaState,
};
use cdk::wallet::{ReceiveOptions, Wallet, WalletConfig, WalletRepository, WalletRepositoryBuilder};

/// NUT-13 P2PK derivation constants (m/129373'/10'/0'/0'/i, matching CDK's wallet/p2pk.rs).
const P2PK_PURPOSE: u32 = 129373;
const P2PK_ACCOUNT: u32 = 10;
use cdk_redb::WalletRedbDatabase;
use serde_json::{json, Value};
use zeroize::Zeroizing;

use crate::state::{
    hash_secret, CachedMint, InboxEntry, LockPubkey, PublicState, SecretState, SentRecord,
    P2PK_POOL_AHEAD,
};

pub const MAX_RECEIVE_BYTES: usize = 65_536;
pub const MAX_RECEIVE_COINS: usize = 64;

pub fn now_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// Enforce HTTPS for mint URLs (allows localhost HTTP only when CS_VAULT_ALLOW_LOCALHOST=1 or in unit tests).
pub fn validate_mint_url(url: &str) -> Result<MintUrl> {
    let trimmed = url.trim().trim_end_matches('/');
    let allow_local = cfg!(test) || std::env::var_os("CS_VAULT_ALLOW_LOCALHOST").is_some();
    if trimmed.starts_with("https://") {
        // ok
    } else if allow_local
        && (trimmed.starts_with("http://127.0.0.1") || trimmed.starts_with("http://localhost"))
    {
        // local mock mint in tests
    } else {
        bail!("mint URL must use https://");
    }
    MintUrl::from_str(trimmed).map_err(|e| anyhow!("invalid mint URL: {e}"))
}

/// Require NUT-11 (P2PK), NUT-12 (DLEQ), NUT-07 (state check), and NUT-09 (restore).
pub fn verify_mint_capabilities(info: &MintInfo) -> Result<()> {
    if !info.nuts.nut11.supported {
        bail!("mint does not advertise NUT-11 (P2PK locks): unsafe for offline receive");
    }
    if !info.nuts.nut12.supported {
        bail!("mint does not advertise NUT-12 (DLEQ proofs): cannot verify coins offline");
    }
    if !info.nuts.nut07.supported {
        bail!("mint does not advertise NUT-07 (proof state checks)");
    }
    if !info.nuts.nut09.supported {
        bail!("mint does not advertise NUT-09 (seed restore)");
    }
    Ok(())
}

/// Derive the NUT-13 P2PK keypair at `m/129373'/10'/0'/0'/index` from a 64-byte BIP-39 seed.
pub fn derive_p2pk_secret(seed: &[u8; 64], index: u32) -> Result<SecretKey> {
    let path = DerivationPath::from(vec![
        ChildNumber::from_hardened_idx(P2PK_PURPOSE)?,
        ChildNumber::from_hardened_idx(P2PK_ACCOUNT)?,
        ChildNumber::from_hardened_idx(0)?,
        ChildNumber::from_hardened_idx(0)?,
        ChildNumber::from_normal_idx(index)?,
    ]);
    let xpriv = Xpriv::new_master(Network::Bitcoin, seed)?;
    let secp = bitcoin::secp256k1::Secp256k1::signing_only();
    let sk = xpriv.derive_priv(&secp, &path)?.private_key;
    SecretKey::from_slice(&sk.secret_bytes()).map_err(|e| anyhow!("p2pk key: {e}"))
}

/// Top up the public NUT-13 lock-key pool in `PublicState` so a locked vault always has fresh keys.
pub fn refill_p2pk_pool(seed: &[u8; 64], secrets: &mut SecretState, public: &mut PublicState) -> Result<()> {
    let unused = public.lock_pubkeys.iter().filter(|k| !k.used).count();
    let need = P2PK_POOL_AHEAD.saturating_sub(unused);
    for _ in 0..need {
        let idx = secrets.next_p2pk_index;
        let sk = derive_p2pk_secret(seed, idx)?;
        let pk_hex = sk.public_key().to_hex();
        secrets.next_p2pk_index = secrets.next_p2pk_index.saturating_add(1);
        public.lock_pubkeys.push(LockPubkey {
            index: idx,
            pubkey_hex: pk_hex,
            used: false,
        });
    }
    Ok(())
}

/// Pick the next unused pre-generated NUT-13 pubkey (works even while the vault is LOCKED).
pub fn allocate_lock_pubkey(public: &mut PublicState) -> Result<(u32, String)> {
    if let Some(k) = public.lock_pubkeys.iter_mut().find(|k| !k.used) {
        k.used = true;
        return Ok((k.index, k.pubkey_hex.clone()));
    }
    // Pool exhausted while locked: reuse the newest generated key until next unlock refills the pool.
    if let Some(k) = public.lock_pubkeys.last() {
        return Ok((k.index, k.pubkey_hex.clone()));
    }
    bail!("no pre-generated lock keys available (unlock the vault once)")
}

/// Build a NUT-18 payment request (creqA + CREQB1) using only `PublicState` (works while locked).
pub fn build_payment_request(
    public: &mut PublicState,
    mint_url: &str,
    amount: u64,
    post_url: &str,
) -> Result<Value> {
    let norm = validate_mint_url(mint_url)?;
    let key = norm.to_string();
    let cached = public
        .mints
        .get(&key)
        .ok_or_else(|| anyhow!("mint {key} is not added to this vault"))?;
    if !cached.nut11 || !cached.nut12 {
        bail!("mint {key} does not support NUT-11/NUT-12 offline receive");
    }
    let (idx, pubkey_hex) = allocate_lock_pubkey(public)?;
    let mut id_bytes = [0u8; 4];
    getrandom::getrandom(&mut id_bytes).map_err(|e| anyhow!("getrandom: {e}"))?;
    let id = hex::encode(id_bytes);
    let transport = Transport::builder()
        .transport_type(TransportType::HttpPost)
        .target(post_url.to_string())
        .build()
        .map_err(|e| anyhow!("{e}"))?;
    let mut builder = PaymentRequest::builder()
        .payment_id(id.clone())
        .unit(CurrencyUnit::Sat)
        .single_use(true)
        .add_mint(norm)
        .description("CyberSlate Cashu")
        .add_transport(transport)
        .nut10(Nut10SecretRequest::new(
            Kind::P2PK,
            pubkey_hex.clone(),
            None::<Vec<Vec<String>>>,
        ));
    if amount > 0 {
        builder = builder.amount(Amount::from(amount));
    }
    let req = builder.build();
    let creqb = req.to_bech32_string()?.to_uppercase();
    Ok(json!({
        "request": req.to_string(),
        "creqb": creqb,
        "id": id,
        "pubkey": pubkey_hex,
        "pubkey_index": idx,
        "mint": key,
        "amount": amount,
    }))
}

/// Offline verification of an incoming payment payload (JSON NUT-18 or cashu token).
/// Works completely offline and EVEN WHILE THE VAULT IS LOCKED (uses only `PublicState`).
pub fn check_locked_offline(
    public: &PublicState,
    unlocked_held_secrets: Option<&HashSet<String>>,
    raw_bytes: &[u8],
) -> Result<InboxEntry> {
    if raw_bytes.is_empty() {
        bail!("empty payment");
    }
    if raw_bytes.len() > MAX_RECEIVE_BYTES {
        bail!("payment too large ({} bytes, max {})", raw_bytes.len(), MAX_RECEIVE_BYTES);
    }
    let raw = std::str::from_utf8(raw_bytes)
        .map_err(|_| anyhow!("payment is not valid UTF-8"))?
        .trim();
    if raw.is_empty() {
        bail!("empty payment");
    }

    let (mint_url, proofs) = if raw.starts_with('{') {
        let payload: PaymentRequestPayload =
            serde_json::from_str(raw).map_err(|e| anyhow!("invalid payment payload JSON: {e}"))?;
        (payload.mint, payload.proofs)
    } else {
        let token_str = raw.trim_start_matches("cashu:");
        let token = Token::from_str(token_str).map_err(|e| anyhow!("invalid Cashu token: {e}"))?;
        let mint = token.mint_url()?;
        let cached = public
            .mints
            .get(&mint.to_string())
            .ok_or_else(|| anyhow!("these coins are from an unknown mint ({mint})"))?;
        let proofs = token.proofs(&cached.keysets)?;
        (mint, proofs)
    };

    if proofs.is_empty() {
        bail!("no coins in payment");
    }
    if proofs.len() > MAX_RECEIVE_COINS {
        bail!("too many coins ({}, max {})", proofs.len(), MAX_RECEIVE_COINS);
    }

    let mint_key = mint_url.to_string();
    let cached_mint = public
        .mints
        .get(&mint_key)
        .ok_or_else(|| anyhow!("these coins are from another mint ({mint_key})"))?;

    // Never accept offline coins from a mint that doesn't enforce NUT-11 & NUT-12.
    if !cached_mint.nut11 || !cached_mint.nut12 {
        bail!("mint does not enforce NUT-11/NUT-12 locks");
    }

    // Build set of our pre-generated NUT-13 pubkeys (pubkey -> index).
    let mut our_keys: BTreeMap<PublicKey, u32> = BTreeMap::new();
    for lk in &public.lock_pubkeys {
        if let Ok(pk) = PublicKey::from_str(&lk.pubkey_hex) {
            our_keys.insert(pk, lk.index);
        }
    }
    if our_keys.is_empty() {
        bail!("vault has no registered lock keys");
    }

    // Existing secrets in locked inbox (+ claimed secret hashes + unlocked wallet proofs if available).
    let claimed_hashes: HashSet<&str> = public
        .claimed_secret_hashes
        .iter()
        .map(|s| s.as_str())
        .collect();
    let mut seen: HashSet<String> = HashSet::new();
    for item in &public.inbox {
        for s in &item.secrets {
            seen.insert(s.clone());
        }
    }
    if let Some(held) = unlocked_held_secrets {
        for s in held {
            seen.insert(s.clone());
        }
    }

    let mut matched_index: Option<u32> = None;
    let mut batch_secrets: Vec<String> = Vec::with_capacity(proofs.len());
    let mut ppk_sum: u64 = 0;

    for p in &proofs {
        let sec_str = p.secret.to_string();
        let sec_hash = hash_secret(&sec_str);
        if claimed_hashes.contains(sec_hash.as_str()) || !seen.insert(sec_str.clone()) {
            bail!("these coins were already received (replay)");
        }
        batch_secrets.push(sec_str);

        let ks_hex = p.keyset_id.to_string();
        let keys = cached_mint.keys.get(&ks_hex).ok_or_else(|| {
            anyhow!("unknown keyset {ks_hex} (go online once to refresh this mint's keys)")
        })?;
        // Verify keyset ID matches the cached keys (NUT-02 defense-in-depth).
        let ks_info = cached_mint.keysets.iter().find(|k| k.id == p.keyset_id);
        let ks_check = KeySet {
            id: p.keyset_id,
            unit: CurrencyUnit::Sat,
            active: ks_info.map(|k| k.active),
            keys: keys.clone(),
            input_fee_ppk: ks_info.map(|k| k.input_fee_ppk).unwrap_or(0),
            final_expiry: ks_info.and_then(|k| k.final_expiry),
        };
        if ks_check.verify_id().is_err() {
            bail!("cached keyset {ks_hex} failed ID verification");
        }
        let amount_key = keys
            .amount_key(p.amount)
            .ok_or_else(|| anyhow!("no mint key for amount {}", p.amount))?;

        if p.dleq.is_none() {
            bail!("a coin is missing its mint DLEQ proof: cannot verify offline");
        }
        p.verify_dleq(amount_key)
            .map_err(|_| anyhow!("invalid DLEQ proof: mint did not sign this coin"))?;

        match SpendingConditions::try_from(&p.secret) {
            Ok(SpendingConditions::P2PKConditions { data, conditions }) => {
                let idx = *our_keys
                    .get(&data)
                    .ok_or_else(|| anyhow!("a coin is locked to someone else's key"))?;
                if let Some(prev) = matched_index {
                    if prev != idx {
                        // Still our key; keep the first or allow mixed indices from our pool.
                    }
                } else {
                    matched_index = Some(idx);
                }
                if let Some(c) = conditions {
                    if c.locktime.is_some()
                        || c.refund_keys.as_ref().is_some_and(|v| !v.is_empty())
                        || c.pubkeys.as_ref().is_some_and(|v| !v.is_empty())
                        || c.num_sigs.is_some_and(|n| n != 1)
                        || c.num_sigs_refund.is_some()
                    {
                        bail!("a coin has unsafe conditions (refund key, locktime, or extra signers)");
                    }
                }
            }
            _ => bail!("a coin is not P2PK-locked to this vault: only safe to receive online"),
        }

        let ks_fee = cached_mint
            .keysets
            .iter()
            .find(|k| k.id == p.keyset_id)
            .map(|k| k.input_fee_ppk)
            .unwrap_or(0);
        ppk_sum = ppk_sum.saturating_add(ks_fee);
    }

    let amount = u64::from(proofs.total_amount()?);
    let fee = ppk_sum.div_ceil(1000).min(amount);
    let keep = amount.saturating_sub(fee);
    let coins = amounts_desc(&proofs);
    let token = Token::new(mint_url, proofs, None, CurrencyUnit::Sat).to_string();

    Ok(InboxEntry {
        timestamp: now_secs(),
        mint_url: mint_key,
        amount,
        fee,
        keep,
        coins,
        token,
        pubkey_index: matched_index.unwrap_or(0),
        secrets: batch_secrets,
    })
}

pub fn amounts_desc(p: &Proofs) -> Vec<u64> {
    let mut a: Vec<u64> = p.iter().map(|x| u64::from(x.amount)).collect();
    a.sort_unstable_by(|x, y| y.cmp(x));
    a
}

fn keyset_ids(p: &Proofs) -> Vec<String> {
    let mut k: Vec<String> = p.iter().map(|x| x.keyset_id.to_string()).collect();
    k.sort();
    k.dedup();
    k
}

/// Pick the fewest coins (largest first; exact for powers of 2) that sum to `target`.
pub fn pick_coins(coins: &[u64], target: u64) -> Option<Vec<usize>> {
    if target == 0 {
        return None;
    }
    let mut idx: Vec<usize> = (0..coins.len()).collect();
    idx.sort_unstable_by(|&a, &b| coins[b].cmp(&coins[a]));
    let (mut left, mut out) = (target, Vec::new());
    for i in idx {
        if coins[i] <= left {
            left -= coins[i];
            out.push(i);
            if left == 0 {
                return Some(out);
            }
        }
    }
    None
}

pub fn short_of_change(coins: &[u64]) -> bool {
    let total: u64 = coins.iter().sum();
    (1..=total.min(100)).any(|n| pick_coins(coins, n).is_none())
}

/// Live unlocked Cashu wallet runtime backed by a private RAM `redb` database.
pub struct UnlockedWallet {
    pub repo: WalletRepository,
    pub db: Arc<WalletRedbDatabase>,
    pub seed: Zeroizing<[u8; 64]>,
    pub redb_path: std::path::PathBuf,
}

impl UnlockedWallet {
    pub async fn open(
        work_dir: &Path,
        secrets: &SecretState,
        public: &PublicState,
        redb_bytes: &[u8],
    ) -> Result<Self> {
        std::fs::create_dir_all(work_dir)?;
        let redb_path = work_dir.join("wallet.redb");
        if !redb_bytes.is_empty() {
            crate::crypto::write_atomic_0600(&redb_path, redb_bytes)?;
        } else {
            let _ = std::fs::remove_file(&redb_path);
        }
        let db = Arc::new(WalletRedbDatabase::new(&redb_path)?);
        let mnemonic = Mnemonic::from_str(secrets.wallet_mnemonic.trim())?;
        let seed = Zeroizing::new(mnemonic.to_seed_normalized(""));
        let mix = std::env::var("CS_VAULT_MIX")
            .ok()
            .and_then(|v| v.parse().ok())
            .unwrap_or(3usize);

        let repo = WalletRepositoryBuilder::new()
            .localstore(db.clone())
            .seed(*seed)
            .build()
            .await?;

        for url in public.mints.keys() {
            if let Ok(mu) = MintUrl::from_str(url) {
                let cfg = WalletConfig::new().with_target_proof_count(mix);
                let _ = repo.create_wallet(mu, CurrencyUnit::Sat, Some(cfg)).await;
            }
        }
        Ok(Self {
            repo,
            db,
            seed,
            redb_path,
        })
    }

    pub fn mix_target() -> usize {
        std::env::var("CS_VAULT_MIX")
            .ok()
            .and_then(|v| v.parse().ok())
            .unwrap_or(3)
    }

    pub async fn wallet_for(&self, mint_url: &str) -> Result<Wallet> {
        let mu = validate_mint_url(mint_url)?;
        if let Ok(w) = self.repo.get_wallet(&mu, &CurrencyUnit::Sat).await {
            return Ok(w);
        }
        let cfg = WalletConfig::new().with_target_proof_count(Self::mix_target());
        self.repo
            .create_wallet(mu, CurrencyUnit::Sat, Some(cfg))
            .await
            .map_err(|e| anyhow!("{e}"))
    }

    pub fn read_redb_bytes(&self) -> Result<Vec<u8>> {
        if self.redb_path.exists() {
            Ok(std::fs::read(&self.redb_path)?)
        } else {
            Ok(Vec::new())
        }
    }

    /// Collect every proof secret currently held in the DB (for replay defense while unlocked).
    pub async fn all_held_secrets(&self) -> HashSet<String> {
        let mut out = HashSet::new();
        if let Ok(proofs) = self.db.get_proofs(None, None, None, None).await {
            for p in proofs {
                out.insert(p.proof.secret.to_string());
            }
        }
        out
    }

    /// Derive all NUT-13 P2PK signing keys up to `next_p2pk_index` into a zeroizing Vec.
    pub fn p2pk_signing_keys(&self, count: u32) -> Result<Vec<SecretKey>> {
        let mut keys = Vec::with_capacity(count as usize);
        for i in 0..count {
            keys.push(derive_p2pk_secret(&self.seed, i)?);
        }
        Ok(keys)
    }

    /// Add (or refresh) a mint after fetching its MintInfo and verifying required capabilities + NUT-02 keyset IDs.
    pub async fn add_and_verify_mint(
        &self,
        mint_url: &str,
        public: &mut PublicState,
    ) -> Result<CachedMint> {
        let mu = validate_mint_url(mint_url)?;
        let mu_str = mu.to_string();
        let w = self.wallet_for(&mu_str).await?;
        let info = w
            .fetch_mint_info()
            .await?
            .ok_or_else(|| anyhow!("mint returned no /v1/info"))?;
        verify_mint_capabilities(&info)?;

        let loaded = w.keysets(KeysetLoadPolicy::Refresh).await?;
        let mut keysets = Vec::new();
        let mut verified_keys = BTreeMap::new();
        for ks in loaded {
            if ks.unit != CurrencyUnit::Sat {
                continue;
            }
            ks.verify_id()
                .map_err(|_| anyhow!("mint keyset {} failed NUT-02 ID check", ks.id))?;
            verified_keys.insert(ks.id.to_string(), ks.keys);
            keysets.push(KeySetInfo {
                id: ks.id,
                unit: ks.unit,
                active: ks.active.unwrap_or(true),
                input_fee_ppk: ks.input_fee_ppk,
                final_expiry: ks.final_expiry,
            });
        }
        if verified_keys.is_empty() {
            bail!("mint has no valid sat keysets");
        }
        let fee_ppk = keysets
            .iter()
            .filter(|k| k.active && k.unit == CurrencyUnit::Sat)
            .map(|k| k.input_fee_ppk)
            .max()
            .unwrap_or(0);

        let cached = CachedMint {
            url: mu_str.clone(),
            name: info.name.clone(),
            description: info.description.clone(),
            motd: info.motd.clone(),
            version: info.version.as_ref().map(|v| v.to_string()),
            fee_ppk,
            nut07: info.nuts.nut07.supported,
            nut09: info.nuts.nut09.supported,
            nut11: info.nuts.nut11.supported,
            nut12: info.nuts.nut12.supported,
            keysets,
            keys: verified_keys,
        };
        public.mints.insert(mu_str, cached.clone());
        Ok(cached)
    }

    /// Multi-mint summary including advisory cap warning.
    pub async fn summary(&self, secrets: &SecretState, public: &PublicState) -> Result<Value> {
        let mut total_balance = 0u64;
        let mut total_out = 0u64;
        let mut total_inbox = 0u64;
        let mut per_mint = Vec::new();

        for (url, cached) in &public.mints {
            let w = self.wallet_for(url).await?;
            let unspent = w.get_unspent_proofs().await?;
            let pending = w.get_pending_spent_proofs().await?;
            let bal = u64::from(unspent.total_amount()?);
            let out = u64::from(pending.total_amount()?);
            let inbox = public.inbox_total_for(url);
            total_balance = total_balance.saturating_add(bal);
            total_out = total_out.saturating_add(out);
            total_inbox = total_inbox.saturating_add(inbox);
            per_mint.push(json!({
                "url": url,
                "name": cached.name,
                "balance": bal,
                "out": out,
                "inbox": inbox,
                "coins": amounts_desc(&unspent),
                "fee_ppk": cached.fee_ppk,
            }));
        }
        let over_cap = secrets.advisory_cap_sats > 0 && total_balance > secrets.advisory_cap_sats;
        Ok(json!({
            "locked": false,
            "balance": total_balance,
            "out": total_out,
            "inbox": total_inbox,
            "inbox_count": public.inbox.len(),
            "advisory_cap_sats": secrets.advisory_cap_sats,
            "over_cap": over_cap,
            "backup_verified": secrets.backup_verified,
            "mints": per_mint,
        }))
    }

    pub async fn coins(&self, mint_url: &str, public: &PublicState) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let unspent = w.get_unspent_proofs().await?;
        let pending = w.get_pending_spent_proofs().await?;
        Ok(json!({
            "mint": w.mint_url.to_string(),
            "balance": u64::from(unspent.total_amount()?),
            "coins": amounts_desc(&unspent),
            "out": u64::from(pending.total_amount()?),
            "inbox": public.inbox_total_for(&w.mint_url.to_string()),
        }))
    }

    /// Offline exact-coin payment: marks proofs PendingSpent, records in encrypted SecretState, returns QR + token.
    /// ONLY callable from `trusted` role (never `app`).
    pub async fn pay_exact(
        &self,
        mint_url: &str,
        want: &[u64],
        secrets: &mut SecretState,
    ) -> Result<Value> {
        if want.is_empty() {
            bail!("choose at least one coin");
        }
        let w = self.wallet_for(mint_url).await?;
        let mut have = w.get_unspent_proofs().await?;
        let mut chosen = Proofs::new();
        for &a in want {
            let i = have
                .iter()
                .position(|p| u64::from(p.amount) == a)
                .ok_or_else(|| anyhow!("no coin of {a} sat left"))?;
            chosen.push(have.remove(i));
        }
        self.give_proofs(&w, chosen, secrets).await
    }

    /// Offline exact-amount payment (fewest coins, largest first). ONLY callable from `trusted` role.
    pub async fn pay_amount(
        &self,
        mint_url: &str,
        target: u64,
        secrets: &mut SecretState,
    ) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let have = w.get_unspent_proofs().await?;
        let vals: Vec<u64> = have.iter().map(|p| u64::from(p.amount)).collect();
        match pick_coins(&vals, target) {
            Some(ix) => {
                let chosen: Proofs = ix.into_iter().map(|i| have[i].clone()).collect();
                self.give_proofs(&w, chosen, secrets).await
            }
            None => {
                let total: u64 = vals.iter().sum();
                let over = (target + 1..=total).find(|&m| pick_coins(&vals, m).is_some());
                bail!(
                    "no coins make exactly {target} sat{}",
                    over.map(|o| format!(" (next exact amount: {o} sat)"))
                        .unwrap_or_default()
                )
            }
        }
    }

    async fn give_proofs(
        &self,
        w: &Wallet,
        coins: Proofs,
        secrets: &mut SecretState,
    ) -> Result<Value> {
        let amount = u64::from(coins.total_amount()?);
        let token = Token::new(w.mint_url.clone(), coins.clone(), None, w.unit.clone()).to_string();
        let bare: Proofs = coins
            .iter()
            .cloned()
            .map(|mut p| {
                p.dleq = None;
                p
            })
            .collect();
        let qr = Token::new(w.mint_url.clone(), bare, None, w.unit.clone()).to_string();
        let coin_vals = amounts_desc(&coins);
        secrets.sent.push(SentRecord {
            timestamp: now_secs(),
            mint_url: w.mint_url.to_string(),
            amount,
            coins: coin_vals.clone(),
            token: token.clone(),
            taken_back: false,
        });
        let ys = coins.ys()?;
        let tx_id = TransactionId::new(ys.clone()).to_string();
        w.localstore
            .update_proofs_state(ys, State::PendingSpent)
            .await?;
        Ok(json!({
            "id": tx_id,
            "mint": w.mint_url.to_string(),
            "amount": amount,
            "coins": coin_vals,
            "qr": qr,
            "chars": qr.len(),
        }))
    }

    /// Take back an unredeemed outgoing payment (by index or token id).
    pub async fn takeback(
        &self,
        mint_url: &str,
        tx_id: &str,
        secrets: &mut SecretState,
    ) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let ks = w
            .localstore
            .get_mint_keysets(w.mint_url.clone())
            .await?
            .unwrap_or_default();
        let mut found_idx = None;
        let mut found_proofs = None;
        for (i, s) in secrets.sent.iter().enumerate().rev() {
            if s.mint_url != w.mint_url.to_string() {
                continue;
            }
            if let Ok(tok) = Token::from_str(&s.token) {
                if let Ok(proofs) = tok.proofs(&ks) {
                    if let Ok(ys) = proofs.ys() {
                        if TransactionId::new(ys).to_string() == tx_id {
                            found_idx = Some(i);
                            found_proofs = Some(proofs);
                            break;
                        }
                    }
                }
            }
        }
        let (idx, proofs) = match (found_idx, found_proofs) {
            (Some(i), Some(p)) => (i, p),
            _ => bail!("payment {tx_id} not found"),
        };
        let states = w.check_proofs_spent(proofs.clone()).await?;
        if states.iter().any(|s| s.state != State::Unspent) {
            bail!("already redeemed");
        }
        w.localstore
            .update_proofs_state(proofs.ys()?, State::Unspent)
            .await?;
        secrets.sent[idx].taken_back = true;
        Ok(json!({ "back": u64::from(proofs.total_amount()?) }))
    }

    /// Claim all locked inbox entries for a mint (or all mints if mint_url is None).
    pub async fn claim_inbox(
        &self,
        mint_filter: Option<&str>,
        secrets: &SecretState,
        public: &mut PublicState,
    ) -> Result<Value> {
        let p2pk_keys = self.p2pk_signing_keys(secrets.next_p2pk_index)?;
        let mut claimed_sats = 0u64;
        let mut remaining = Vec::new();
        let inbox = std::mem::take(&mut public.inbox);
        for entry in inbox {
            if let Some(mf) = mint_filter {
                if entry.mint_url != mf {
                    remaining.push(entry);
                    continue;
                }
            }
            let w = match self.wallet_for(&entry.mint_url).await {
                Ok(w) => w,
                Err(_) => {
                    remaining.push(entry);
                    continue;
                }
            };
            let opts = ReceiveOptions {
                p2pk_signing_keys: p2pk_keys.clone(),
                ..Default::default()
            };
            match w.receive(&entry.token, opts).await {
                Ok(n) => {
                    claimed_sats = claimed_sats.saturating_add(u64::from(n));
                    for sec in &entry.secrets {
                        public.record_claimed_secret(sec);
                    }
                }
                Err(e) if e.to_string().to_lowercase().contains("spent") => {
                    // Already claimed — drop from inbox and block future offline replays.
                    for sec in &entry.secrets {
                        public.record_claimed_secret(sec);
                    }
                }
                Err(_) => {
                    remaining.push(entry);
                }
            }
        }
        public.inbox = remaining;
        Ok(json!({
            "claimed": claimed_sats,
            "left": public.inbox_total(),
            "inbox_count": public.inbox.len(),
        }))
    }

    pub async fn settle(&self, mint_url: &str) -> Result<(u64, u64)> {
        let w = self.wallet_for(mint_url).await?;
        let out = w.get_pending_spent_proofs().await?;
        let mut redeemed = 0u64;
        if !out.is_empty() {
            let states = w.check_proofs_spent(out.clone()).await?;
            let mut gone = Vec::new();
            for (p, s) in out.iter().zip(states.iter()) {
                if s.state == State::Spent {
                    redeemed = redeemed.saturating_add(u64::from(p.amount));
                    gone.push(p.y()?);
                }
            }
            if !gone.is_empty() {
                w.localstore.update_proofs(vec![], gone).await?;
            }
        }
        let still_out = u64::from(w.get_pending_spent_proofs().await?.total_amount()?);
        Ok((redeemed, still_out))
    }

    async fn forget_repeat_sagas(w: &Wallet) -> Result<usize> {
        let sagas = w.localstore.get_incomplete_sagas().await?;
        let done: Vec<HashSet<PublicKey>> = w
            .list_transactions(Some(TransactionDirection::Incoming))
            .await?
            .into_iter()
            .filter(|t| t.status == TransactionStatus::Completed)
            .map(|t| t.ys.into_iter().collect())
            .collect();
        let mut n = 0;
        for saga in sagas
            .iter()
            .filter(|s| s.mint_url == w.mint_url && matches!(s.state, WalletSagaState::Receive(_)))
        {
            let ys: Vec<PublicKey> = w
                .localstore
                .get_reserved_proofs(&saga.id)
                .await?
                .iter()
                .map(|p| p.y)
                .collect();
            if ys.is_empty() || !done.iter().any(|d| ys.iter().all(|y| d.contains(y))) {
                continue;
            }
            w.localstore.update_proofs(vec![], ys).await?;
            w.localstore.delete_saga(&saga.id).await?;
            n += 1;
        }
        Ok(n)
    }

    /// Online maintenance for a mint: recover sagas, refresh keysets, claim inbox, settle given, restock if short.
    pub async fn tidy(
        &self,
        mint_url: &str,
        secrets: &SecretState,
        public: &mut PublicState,
    ) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let _ = Self::forget_repeat_sagas(&w).await;
        let _ = w.recover_incomplete_sagas().await;
        let _ = self.add_and_verify_mint(mint_url, public).await;
        let claim_res = self
            .claim_inbox(Some(&w.mint_url.to_string()), secrets, public)
            .await?;
        let (redeemed, out) = self.settle(mint_url).await?;
        let unspent = w.get_unspent_proofs().await?;
        let restocked = short_of_change(&amounts_desc(&unspent));
        if restocked && !unspent.is_empty() {
            w.swap(None, SplitTarget::default(), unspent, None, false, false)
                .await?;
        }
        let after = w.get_unspent_proofs().await?;
        let bal = u64::from(after.total_amount()?);
        Ok(json!({
            "mint": w.mint_url.to_string(),
            "claimed": claim_res["claimed"],
            "redeemed": redeemed,
            "out": out,
            "restocked": restocked,
            "inbox": public.inbox_total_for(&w.mint_url.to_string()),
            "balance": bal,
            "coins": amounts_desc(&after),
            "over_cap": secrets.advisory_cap_sats > 0 && bal > secrets.advisory_cap_sats,
        }))
    }

    pub async fn restock(&self, mint_url: &str) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let c = w.get_unspent_proofs().await?;
        if !c.is_empty() {
            w.swap(None, SplitTarget::default(), c, None, false, false)
                .await?;
        }
        let after = w.get_unspent_proofs().await?;
        Ok(json!({
            "mint": w.mint_url.to_string(),
            "balance": u64::from(after.total_amount()?),
            "coins": amounts_desc(&after),
        }))
    }

    pub async fn mint_quote_create(
        &self,
        mint_url: &str,
        amount: u64,
        secrets: &SecretState,
    ) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let q = w
            .mint_quote(PaymentMethod::BOLT11, Some(Amount::from(amount)), None, None)
            .await?;
        let cur = u64::from(w.get_unspent_proofs().await?.total_amount()?);
        let would_exceed = secrets.advisory_cap_sats > 0
            && cur.saturating_add(amount) > secrets.advisory_cap_sats;
        Ok(json!({
            "mint": w.mint_url.to_string(),
            "quote": q.id,
            "invoice": q.request,
            "amount": amount,
            "advisory_over_cap": would_exceed,
            "advisory_cap_sats": secrets.advisory_cap_sats,
        }))
    }

    pub async fn mint_quote_check(&self, mint_url: &str, quote_id: &str) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let s = w.check_mint_quote_status(quote_id).await?;
        let paid = s.state == MintQuoteState::Paid || s.state == MintQuoteState::Issued;
        Ok(json!({
            "quote": quote_id,
            "state": format!("{:?}", s.state),
            "paid": paid,
        }))
    }

    pub async fn mint_quote_mint(
        &self,
        mint_url: &str,
        quote_id: &str,
        wait_secs: u64,
    ) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let t0 = Instant::now();
        loop {
            let s = w.check_mint_quote_status(quote_id).await?;
            if s.state == MintQuoteState::Paid || s.state == MintQuoteState::Issued {
                let p = w.mint(quote_id, SplitTarget::default(), None).await?;
                return Ok(json!({
                    "minted": u64::from(p.total_amount()?),
                    "coins": amounts_desc(&p),
                }));
            }
            if wait_secs == 0 || t0.elapsed() >= Duration::from_secs(wait_secs) {
                bail!("invoice not yet paid");
            }
            tokio::time::sleep(Duration::from_secs(2)).await;
        }
    }

    pub async fn receive_online(
        &self,
        mint_url: &str,
        token: &str,
        secrets: &SecretState,
        public: &mut PublicState,
    ) -> Result<Value> {
        let clean = token.trim().trim_start_matches("cashu:");
        let target_mint = if mint_url.trim().is_empty() {
            let tok = Token::from_str(clean).map_err(|e| anyhow!("invalid Cashu token: {e}"))?;
            let mu = tok.mint_url()?.to_string();
            if !public.mints.contains_key(&mu) {
                bail!("token is from an unknown mint ({mu}) — add it in Mints first");
            }
            mu
        } else {
            mint_url.to_string()
        };
        let w = self.wallet_for(&target_mint).await?;
        let p2pk_keys = self.p2pk_signing_keys(secrets.next_p2pk_index)?;
        let opts = ReceiveOptions {
            p2pk_signing_keys: p2pk_keys,
            ..Default::default()
        };
        let n = w.receive(clean, opts).await?;
        if let Ok(tok) = Token::from_str(clean) {
            if let Ok(mu) = tok.mint_url() {
                if let Some(cached) = public.mints.get(&mu.to_string()).cloned() {
                    if let Ok(proofs) = tok.proofs(&cached.keysets) {
                        for p in proofs {
                            if matches!(
                                SpendingConditions::try_from(&p.secret),
                                Ok(SpendingConditions::P2PKConditions { .. })
                            ) {
                                public.record_claimed_secret(&p.secret.to_string());
                            }
                        }
                    }
                }
            }
        }
        Ok(json!({ "received": u64::from(n), "mint": w.mint_url.to_string() }))
    }

    /// NUT-09 seed restore across an added mint (or all added mints).
    pub async fn restore_mints(
        &self,
        mint_filter: Option<&str>,
        public: &PublicState,
    ) -> Result<Value> {
        let mut total = 0u64;
        let mut results = Vec::new();
        for url in public.mints.keys() {
            if let Some(mf) = mint_filter {
                if url != mf {
                    continue;
                }
            }
            let w = self.wallet_for(url).await?;
            let restored = w.restore().await?;
            let n = u64::from(restored.unspent);
            total = total.saturating_add(n);
            results.push(json!({
                "mint": url,
                "unspent": n,
                "spent": u64::from(restored.spent),
                "pending": u64::from(restored.pending),
            }));
        }
        Ok(json!({ "restored": total, "mints": results }))
    }

    /// Combined history across one or all mints (never exposes bearer token strings to `app`!).
    pub async fn history(
        &self,
        mint_filter: Option<&str>,
        limit: usize,
        secrets: &SecretState,
        public: &PublicState,
    ) -> Result<Value> {
        let mut entries: Vec<(u64, Value)> = Vec::new();

        for url in public.mints.keys() {
            if let Some(mf) = mint_filter {
                if url != mf {
                    continue;
                }
            }
            let w = self.wallet_for(url).await?;
            let out_ys: HashSet<_> = w.get_pending_spent_proofs().await?.ys()?.into_iter().collect();
            let unspent_ys: HashSet<_> = w.get_unspent_proofs().await?.ys()?.into_iter().collect();
            let ks = w
                .localstore
                .get_mint_keysets(w.mint_url.clone())
                .await?
                .unwrap_or_default();

            for t in w
                .list_transactions(Some(TransactionDirection::Incoming))
                .await?
            {
                if t.status != TransactionStatus::Completed {
                    continue;
                }
                let how = if t.quote_id.is_some() {
                    "lightning"
                } else {
                    "ecash"
                };
                let mut v = json!({
                    "t": t.timestamp,
                    "dir": "in",
                    "how": how,
                    "amount": u64::from(t.amount),
                    "fee": u64::from(t.fee),
                    "state": "done",
                    "id": t.id().to_string(),
                    "ncoins": t.ys.len(),
                    "mint": t.mint_url.to_string(),
                    "unit": t.unit.to_string(),
                });
                if let Ok(p) = w.localstore.get_proofs_by_ys(t.ys.clone()).await {
                    if !p.is_empty() && p.len() == t.ys.len() {
                        let pr: Proofs = p.into_iter().map(|i| i.proof).collect();
                        v["coins"] = json!(amounts_desc(&pr));
                        v["keysets"] = json!(keyset_ids(&pr));
                    }
                }
                if let Some(m) = &t.memo {
                    v["memo"] = json!(m);
                }
                if let Some(q) = &t.quote_id {
                    v["quote"] = json!(q);
                }
                if let Some(r) = &t.payment_request {
                    v["invoice"] = json!(r);
                }
                if let Some(m) = &t.payment_method {
                    v["method"] = json!(m.to_string());
                }
                entries.push((t.timestamp, v));
            }

            let mut listed = HashSet::new();
            for s in secrets.sent.iter().rev() {
                if s.mint_url != *url {
                    continue;
                }
                let Ok(tok) = Token::from_str(&s.token) else {
                    continue;
                };
                let Ok(proofs) = tok.proofs(&ks) else {
                    continue;
                };
                let Ok(ys) = proofs.ys() else { continue };
                if proofs.is_empty() {
                    continue;
                }
                let reused = ys.iter().any(|y| listed.contains(y));
                let state = if !reused && !s.taken_back && ys.iter().all(|y| out_ys.contains(y)) {
                    "out"
                } else if reused || s.taken_back || ys.iter().any(|y| unspent_ys.contains(y)) {
                    "back"
                } else {
                    "redeemed"
                };
                let bare: Proofs = proofs
                    .iter()
                    .cloned()
                    .map(|mut p| {
                        p.dleq = None;
                        p
                    })
                    .collect();
                let qr_chars = Token::new(w.mint_url.clone(), bare, None, w.unit.clone())
                    .to_string()
                    .len();
                listed.extend(ys.iter().cloned());
                entries.push((
                    s.timestamp,
                    json!({
                        "t": s.timestamp,
                        "dir": "out",
                        "how": "ecash",
                        "amount": s.amount,
                        "coins": s.coins,
                        "ncoins": s.coins.len(),
                        "state": state,
                        "id": TransactionId::new(ys).to_string(),
                        "keysets": keyset_ids(&proofs),
                        "chars": qr_chars,
                        "mint": s.mint_url,
                        "unit": "sat",
                    }),
                ));
            }
        }

        for item in &public.inbox {
            if let Some(mf) = mint_filter {
                if item.mint_url != mf {
                    continue;
                }
            }
            let mut v = json!({
                "t": item.timestamp,
                "dir": "in",
                "how": "ecash",
                "amount": item.amount,
                "fee": item.fee,
                "state": "unclaimed",
                "coins": item.coins,
                "ncoins": item.coins.len(),
                "mint": item.mint_url,
                "unit": "sat",
            });
            if let Ok(tok) = Token::from_str(item.token.trim()) {
                if let Some(cached) = public.mints.get(&item.mint_url) {
                    if let Ok(p) = tok.proofs(&cached.keysets) {
                        v["keysets"] = json!(keyset_ids(&p));
                        if let Ok(ys) = p.ys() {
                            v["id"] = json!(TransactionId::new(ys).to_string());
                        }
                    }
                }
                if let Some(m) = tok.memo() {
                    v["memo"] = json!(m);
                }
            }
            entries.push((item.timestamp, v));
        }

        entries.sort_by(|a, b| b.0.cmp(&a.0));
        let history: Vec<Value> = entries.into_iter().take(limit).map(|x| x.1).collect();
        Ok(json!({ "history": history }))
    }

    /// Re-retrieve a pending outgoing payment's bare QR for re-display on a trusted screen ONLY.
    pub async fn pending_qr(&self, mint_url: &str, tx_id: &str, secrets: &SecretState) -> Result<Value> {
        let w = self.wallet_for(mint_url).await?;
        let ks = w
            .localstore
            .get_mint_keysets(w.mint_url.clone())
            .await?
            .unwrap_or_default();
        for s in secrets.sent.iter().rev() {
            if s.mint_url != w.mint_url.to_string() {
                continue;
            }
            if let Ok(tok) = Token::from_str(&s.token) {
                if let Ok(proofs) = tok.proofs(&ks) {
                    if let Ok(ys) = proofs.ys() {
                        if TransactionId::new(ys).to_string() == tx_id {
                            let bare: Proofs = proofs
                                .into_iter()
                                .map(|mut p| {
                                    p.dleq = None;
                                    p
                                })
                                .collect();
                            let qr = Token::new(w.mint_url.clone(), bare, None, w.unit.clone())
                                .to_string();
                            return Ok(json!({
                                "id": tx_id,
                                "mint": s.mint_url,
                                "amount": s.amount,
                                "coins": s.coins,
                                "qr": qr,
                                "chars": qr.len(),
                            }));
                        }
                    }
                }
            }
        }
        bail!("pending payment {tx_id} not found")
    }
}
