//! Vault state structures:
//! - `PublicState` (`public.json`): readable while locked — ZERO private keys, ZERO balances, ZERO history.
//!   Contains added mints' verified info & keysets, pre-generated NUT-13 lock *public* keys, locked-receive
//!   inbox of verified P2PK-locked coins, and wrong-passphrase attempt tracking.
//! - `SecretState` (inside `vault.enc` only): wallet 12-word mnemonic, advisory cap, sent/back history,
//!   testnet Bitcoin seeds, watch-only xpubs. Never touches flash in plaintext.
//! - `VaultBundle`: serialized SecretState + raw `wallet.redb` bytes sealed inside `vault.enc`.

use std::collections::BTreeMap;
use std::fs;
use std::path::Path;

use anyhow::Result;
use bitcoin::hashes::{sha256, Hash};
use cdk::nuts::{KeySetInfo, Keys};
use serde::{Deserialize, Serialize};
use zeroize::{Zeroize, ZeroizeOnDrop};

use crate::crypto::write_atomic_0600;

pub const DEFAULT_ADVISORY_CAP_SATS: u64 = 50_000;
pub const DEFAULT_WIPE_AFTER_VERIFIED: u32 = 10;
pub const P2PK_POOL_AHEAD: usize = 20;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CachedMint {
    pub url: String,
    pub name: Option<String>,
    pub description: Option<String>,
    pub motd: Option<String>,
    pub version: Option<String>,
    pub fee_ppk: u64,
    pub nut07: bool,
    pub nut09: bool,
    pub nut11: bool,
    pub nut12: bool,
    pub keysets: Vec<KeySetInfo>,
    /// Keyset ID (hex) -> verified Mint Keys for offline DLEQ checking while locked.
    pub keys: BTreeMap<String, Keys>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct LockPubkey {
    pub index: u32,
    pub pubkey_hex: String,
    pub used: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct InboxEntry {
    pub timestamp: u64,
    pub mint_url: String,
    pub amount: u64,
    pub fee: u64,
    pub keep: u64,
    pub coins: Vec<u64>,
    pub token: String,
    pub pubkey_index: u32,
    /// Proof secret strings, kept for O(1) offline replay detection while locked.
    pub secrets: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PublicState {
    pub version: u32,
    pub failed_attempts: u32,
    pub locked_until: u64,
    /// 0 until backup_verified is confirmed, then 10.
    pub wipe_after: u32,
    pub mints: BTreeMap<String, CachedMint>,
    pub lock_pubkeys: Vec<LockPubkey>,
    pub inbox: Vec<InboxEntry>,
    /// SHA-256 hex digests of previously claimed proof secrets so replayed tokens
    /// are rejected offline even after claiming and while the vault is locked.
    #[serde(default)]
    pub claimed_secret_hashes: Vec<String>,
}

impl Default for PublicState {
    fn default() -> Self {
        Self {
            version: 1,
            failed_attempts: 0,
            locked_until: 0,
            wipe_after: 0,
            mints: BTreeMap::new(),
            lock_pubkeys: Vec::new(),
            inbox: Vec::new(),
            claimed_secret_hashes: Vec::new(),
        }
    }
}

pub fn hash_secret(secret: &str) -> String {
    hex::encode(sha256::Hash::hash(secret.as_bytes()))
}

impl PublicState {
    pub fn load(path: &Path) -> Self {
        fs::read_to_string(path)
            .ok()
            .and_then(|s| serde_json::from_str(&s).ok())
            .unwrap_or_default()
    }

    pub fn save(&self, path: &Path) -> Result<()> {
        let bytes = serde_json::to_vec_pretty(self)?;
        write_atomic_0600(path, &bytes)
    }

    pub fn inbox_total(&self) -> u64 {
        self.inbox.iter().map(|e| e.amount).sum()
    }

    pub fn inbox_total_for(&self, mint_url: &str) -> u64 {
        self.inbox
            .iter()
            .filter(|e| e.mint_url == mint_url)
            .map(|e| e.amount)
            .sum()
    }

    pub fn record_claimed_secret(&mut self, secret: &str) {
        let h = hash_secret(secret);
        if !self.claimed_secret_hashes.iter().any(|x| x == &h) {
            self.claimed_secret_hashes.push(h);
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, Zeroize, ZeroizeOnDrop)]
pub struct SentRecord {
    pub timestamp: u64,
    pub mint_url: String,
    pub amount: u64,
    pub coins: Vec<u64>,
    pub token: String,
    pub taken_back: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, Zeroize, ZeroizeOnDrop)]
pub struct StoredSeed {
    pub id: String,
    pub label: String,
    /// Always "test" — mainnet seed words are NEVER stored.
    pub net: String,
    pub fingerprint: String,
    pub nwords: usize,
    pub mnemonic: String,
    pub xpub: String,
    pub path: String,
    #[serde(default)]
    #[zeroize(skip)]
    pub last_follow: Option<FollowCache>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct FollowAddress {
    pub chain: u32,
    pub index: u32,
    pub address: String,
    pub balance: u64,
    pub txs: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct FollowCache {
    pub at: u64,
    pub balance: u64,
    pub pending: i64,
    pub used: Vec<FollowAddress>,
    pub next: String,
    #[serde(default)]
    pub next_index: u32,
    pub explorer: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct WatchedXpub {
    pub id: String,
    pub label: String,
    /// "main" or "test" (watch-only xpubs spend nothing, allowed on any network).
    pub net: String,
    pub fingerprint: String,
    pub xpub: String,
    pub path: String,
    pub last_follow: Option<FollowCache>,
}

#[derive(Debug, Clone, Serialize, Deserialize, Zeroize, ZeroizeOnDrop)]
pub struct SecretState {
    pub version: u32,
    pub wallet_mnemonic: String,
    pub backup_verified: bool,
    pub advisory_cap_sats: u64,
    pub next_p2pk_index: u32,
    pub sent: Vec<SentRecord>,
    pub testnet_seeds: Vec<StoredSeed>,
    #[zeroize(skip)]
    pub watch_xpubs: Vec<WatchedXpub>,
}

impl SecretState {
    pub fn new(wallet_mnemonic: String) -> Self {
        Self {
            version: 1,
            wallet_mnemonic,
            backup_verified: false,
            advisory_cap_sats: DEFAULT_ADVISORY_CAP_SATS,
            next_p2pk_index: 0,
            sent: Vec::new(),
            testnet_seeds: Vec::new(),
            watch_xpubs: Vec::new(),
        }
    }
}

#[derive(Serialize, Deserialize)]
pub struct VaultBundle {
    pub secrets: SecretState,
    pub redb_bytes: Vec<u8>,
}

impl Drop for VaultBundle {
    fn drop(&mut self) {
        self.redb_bytes.zeroize();
    }
}
