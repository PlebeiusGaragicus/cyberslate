//! Bitcoin Seeds mechanics (BIP-39 / BIP-84):
//! - Wordlist, random generation, SeedSigner-compatible dice (50/99 rolls) & coin flips (128/256 bits),
//!   final-word checksum calculator, mnemonic check.
//! - HARD SECURITY RULE: mainnet Bitcoin seed words are NEVER stored in the vault.
//!   - Testnet seed words may be saved inside the encrypted vault.
//!   - Watch-only xpubs (xpub/ypub/zpub mainnet, tpub/upub/vpub testnet) may be saved on any network.
//!   - Mainnet seed generation runs ephemerally (returned once to a trusted C screen to write down, never saved).

use std::str::FromStr;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use anyhow::{anyhow, bail, Result};
use bip39::{Language, Mnemonic};
use bitcoin::bip32::{ChildNumber, DerivationPath, Xpriv, Xpub};
use bitcoin::hashes::{sha256, Hash};
use bitcoin::secp256k1::Secp256k1;
use bitcoin::{base58, Address, Network, NetworkKind};
use serde_json::{json, Value};

use crate::state::{FollowAddress, FollowCache, SecretState, StoredSeed, WatchedXpub};

pub fn wordlist() -> &'static [&'static str; 2048] {
    Language::English.word_list()
}

pub fn parse_mnemonic(words: &[String]) -> Result<Mnemonic> {
    let joined: String = words
        .iter()
        .map(|w| w.trim().to_ascii_lowercase())
        .collect::<Vec<_>>()
        .join(" ");
    Mnemonic::parse_in(Language::English, joined).map_err(|e| anyhow!("{e}"))
}

pub fn words_of(m: &Mnemonic) -> Vec<String> {
    m.words().map(|w| w.to_string()).collect()
}

pub fn random_words(nwords: usize) -> Result<Vec<String>> {
    if nwords != 12 && nwords != 24 {
        bail!("nwords must be 12 or 24");
    }
    let m = Mnemonic::generate(nwords)?;
    Ok(words_of(&m))
}

/// 50 (12 words) or 99 (24 words) dice rolls '1'..'6' -> SHA-256 of ASCII string (SeedSigner / bitcoiner.guide).
pub fn dice_words(rolls: &str) -> Result<Vec<String>> {
    let clean: String = rolls.chars().filter(|c| !c.is_whitespace()).collect();
    if !clean.chars().all(|c| ('1'..='6').contains(&c)) {
        bail!("dice rolls must be digits 1-6 only");
    }
    let ent_bytes = match clean.len() {
        50 => 16,
        99 => 32,
        n => bail!("need 50 rolls (12 words) or 99 rolls (24 words), got {n}"),
    };
    let h = sha256::Hash::hash(clean.as_bytes());
    let m = Mnemonic::from_entropy_in(Language::English, &h[..ent_bytes])
        .map_err(|e| anyhow!("{e}"))?;
    Ok(words_of(&m))
}

/// 128 or 256 coin flips ('0'/'1') -> SHA-256 of ASCII string (SeedSigner).
pub fn flips_words(bits: &str) -> Result<Vec<String>> {
    let clean: String = bits.chars().filter(|c| !c.is_whitespace()).collect();
    if !clean.chars().all(|c| c == '0' || c == '1') {
        bail!("coin flips must be 0 or 1 only");
    }
    let ent_bytes = match clean.len() {
        128 => 16,
        256 => 32,
        n => bail!("need 128 flips (12 words) or 256 flips (24 words), got {n}"),
    };
    let h = sha256::Hash::hash(clean.as_bytes());
    let m = Mnemonic::from_entropy_in(Language::English, &h[..ent_bytes])
        .map_err(|e| anyhow!("{e}"))?;
    Ok(words_of(&m))
}

fn free_bits(k: usize) -> Result<u32> {
    match k {
        11 => Ok(7),
        23 => Ok(3),
        _ => bail!("give 11 or 23 words"),
    }
}

fn entropy_with(words: &[String], free: u32, x: u32) -> Result<Vec<u8>> {
    let mut bits = Vec::with_capacity(words.len() * 11 + free as usize);
    for w in words {
        let wl = w.trim().to_ascii_lowercase();
        let i = Language::English
            .find_word(&wl)
            .ok_or_else(|| anyhow!("not a BIP-39 word: {w}"))?;
        for b in (0..11).rev() {
            bits.push((i >> b) & 1 == 1);
        }
    }
    for b in (0..free).rev() {
        bits.push((x >> b) & 1 == 1);
    }
    Ok(bits
        .chunks(8)
        .map(|c| c.iter().fold(0u8, |a, &b| (a << 1) | (b as u8)))
        .collect())
}

pub fn finals(words: &[String]) -> Result<(Vec<String>, u32)> {
    let free = free_bits(words.len())?;
    let mut out = Vec::with_capacity(1 << free);
    for x in 0..(1u32 << free) {
        let ent = entropy_with(words, free, x)?;
        let m = Mnemonic::from_entropy_in(Language::English, &ent).map_err(|e| anyhow!("{e}"))?;
        if let Some(last) = m.words().last() {
            out.push(last.to_string());
        }
    }
    Ok((out, free))
}

pub fn finish(words: &[String], pick: &str) -> Result<Vec<String>> {
    let free = free_bits(words.len())?;
    let pick = pick.trim().to_ascii_lowercase();
    let x = if pick.len() == free as usize && pick.chars().all(|c| c == '0' || c == '1') {
        u32::from_str_radix(&pick, 2)?
    } else if let Some(idx) = Language::English.find_word(&pick) {
        // Upper `free` bits of the 11-bit word index
        (idx as u32) >> (11 - free)
    } else {
        bail!("pick must be a BIP-39 word or {free} binary bits");
    };
    let ent = entropy_with(words, free, x)?;
    let m = Mnemonic::from_entropy_in(Language::English, &ent).map_err(|e| anyhow!("{e}"))?;
    Ok(words_of(&m))
}

fn account_path(main: bool) -> DerivationPath {
    DerivationPath::from_str(if main { "m/84'/0'/0'" } else { "m/84'/1'/0'" }).expect("path")
}

fn fmt_account_path(path: &DerivationPath) -> String {
    let s = path.to_string();
    if s.starts_with("m/") {
        s
    } else {
        format!("m/{s}")
    }
}

pub fn slip132(x: &Xpub) -> String {
    let mut b = x.encode();
    let v: [u8; 4] = if x.network == NetworkKind::Main {
        [0x04, 0xb2, 0x47, 0x46] // zpub
    } else {
        [0x04, 0x5f, 0x1c, 0xf6] // vpub
    };
    b[..4].copy_from_slice(&v);
    base58::encode_check(&b)
}

pub fn parse_xpub(s: &str) -> Result<Xpub> {
    let mut b = base58::decode_check(s.trim()).map_err(|e| anyhow!("not an xpub: {e}"))?;
    if b.len() != 78 {
        bail!("not an xpub (bad length)");
    }
    let main = match &b[..4] {
        [0x04, 0x88, 0xb2, 0x1e] | [0x04, 0x9d, 0x7c, 0xb2] | [0x04, 0xb2, 0x47, 0x46] => true,
        [0x04, 0x35, 0x87, 0xcf] | [0x04, 0x4a, 0x52, 0x62] | [0x04, 0x5f, 0x1c, 0xf6] => false,
        _ => bail!("unknown xpub version bytes"),
    };
    let canon: [u8; 4] = if main {
        [0x04, 0x88, 0xb2, 0x1e]
    } else {
        [0x04, 0x35, 0x87, 0xcf]
    };
    b[..4].copy_from_slice(&canon);
    Xpub::decode(&b).map_err(|e| anyhow!("invalid xpub: {e}"))
}

/// BIP-380 descriptor checksum (8 bech32-like characters after `#`).
pub fn desc_checksum(d: &str) -> String {
    const INPUT: &str = "0123456789()[],'/*abcdefgh@:$%{}IJKLMNOPQRSTUVWXYZ&+-.;<=>?!^_|~ijklmnopqrstuvwxyzABCDEFGH`#\"\\ ";
    const CHARSET: &[u8] = b"qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    fn polymod(mut c: u64, v: u64) -> u64 {
        let c0 = c >> 35;
        c = ((c & 0x7ffffffff) << 5) ^ v;
        for (i, g) in [
            0xf5dee51989u64,
            0xa9fdca3312,
            0x1bab10e32d,
            0x3706b1677a,
            0x644d626ffd,
        ]
        .iter()
        .enumerate()
        {
            if (c0 >> i) & 1 == 1 {
                c ^= g;
            }
        }
        c
    }
    let (mut c, mut cls, mut clscount) = (1u64, 0u64, 0);
    for ch in d.chars() {
        let pos = INPUT.find(ch).unwrap_or(0) as u64;
        c = polymod(c, pos & 31);
        cls = cls * 3 + (pos >> 5);
        clscount += 1;
        if clscount == 3 {
            c = polymod(c, cls);
            cls = 0;
            clscount = 0;
        }
    }
    if clscount > 0 {
        c = polymod(c, cls);
    }
    for _ in 0..8 {
        c = polymod(c, 0);
    }
    c ^= 1;
    (0..8)
        .map(|j| CHARSET[((c >> (5 * (7 - j))) & 31) as usize] as char)
        .collect()
}

fn descriptor_for(xpub: &Xpub, master_fp: Option<&str>, path: &str) -> String {
    let body = match master_fp {
        Some(fp) if !fp.is_empty() => {
            let p_h = path.trim_start_matches("m/").replace('\'', "h");
            format!("wpkh([{fp}/{p_h}]{xpub}/<0;1>/*)")
        }
        _ => format!("wpkh({xpub}/<0;1>/*)"),
    };
    format!("{body}#{}", desc_checksum(&body))
}

pub fn check_words(words: &[String], net: Option<&str>) -> Result<Value> {
    let m = parse_mnemonic(words)?;
    let seed = m.to_seed_normalized("");
    let secp = Secp256k1::new();
    let xpriv = Xpriv::new_master(Network::Testnet, &seed)?;
    let fp = xpriv.fingerprint(&secp).to_string();
    let acct = derive_account_info(words, net.unwrap_or("test"))?;
    Ok(json!({
        "valid": true,
        "fingerprint": fp,
        "nwords": m.word_count(),
        "account": acct,
    }))
}

/// Derive account xpub/zpub/descriptor from words (used for ephemeral mainnet view too, without saving).
pub fn derive_account_info(words: &[String], net: &str) -> Result<Value> {
    let main = match net {
        "main" => true,
        "test" => false,
        _ => bail!("network must be 'main' or 'test'"),
    };
    let m = parse_mnemonic(words)?;
    let seed = m.to_seed_normalized("");
    let secp = Secp256k1::new();
    let network = if main {
        Network::Bitcoin
    } else {
        Network::Testnet
    };
    let master = Xpriv::new_master(network, &seed)?;
    let fp = master.fingerprint(&secp).to_string();
    let path = account_path(main);
    let acct = master.derive_priv(&secp, &path)?;
    let xpub = Xpub::from_priv(&secp, &acct);
    let zpub = slip132(&xpub);
    let path_str = fmt_account_path(&path);
    let desc = descriptor_for(&xpub, Some(&fp), &path_str);
    Ok(json!({
        "net": net,
        "fingerprint": fp,
        "xpub": xpub.to_string(),
        "zpub": zpub,
        "descriptor": desc,
        "path": path_str,
    }))
}

/// Save a TESTNET seed inside encrypted SecretState. Mainnet seeds are unconditionally refused.
pub fn save_testnet_seed(
    secrets: &mut SecretState,
    label: &str,
    net: &str,
    words: &[String],
) -> Result<Value> {
    if net != "test" {
        bail!("mainnet Bitcoin seed words are never stored on CyberSlate (use watch-only xpub or write them down once)");
    }
    let m = parse_mnemonic(words)?;
    let seed = m.to_seed_normalized("");
    let secp = Secp256k1::new();
    let master = Xpriv::new_master(Network::Testnet, &seed)?;
    let fp = master.fingerprint(&secp).to_string();
    let path = account_path(false);
    let acct = master.derive_priv(&secp, &path)?;
    let xpub = Xpub::from_priv(&secp, &acct);
    let id = format!("s-{fp}-test");
    secrets.testnet_seeds.retain(|s| s.id != id);
    secrets.testnet_seeds.push(StoredSeed {
        id: id.clone(),
        label: label.trim().to_string(),
        net: "test".to_string(),
        fingerprint: fp.clone(),
        nwords: m.word_count(),
        mnemonic: m.to_string(),
        xpub: xpub.to_string(),
        path: fmt_account_path(&path),
        last_follow: None,
    });
    Ok(json!({ "id": id, "fingerprint": fp, "net": "test" }))
}

/// Save a watch-only account xpub (mainnet or testnet — spends nothing).
/// An account xpub does not carry its master's fingerprint, only its parent's, so master `fingerprint` is left empty.
pub fn add_watch_xpub(secrets: &mut SecretState, label: &str, xpub_str: &str) -> Result<Value> {
    let xpub = parse_xpub(xpub_str)?;
    let main = xpub.network == NetworkKind::Main;
    let net = if main { "main" } else { "test" };
    let acct_fp = xpub.fingerprint().to_string();
    let id = format!("w-{acct_fp}");
    secrets.watch_xpubs.retain(|w| w.id != id);
    secrets.watch_xpubs.push(WatchedXpub {
        id: id.clone(),
        label: label.trim().to_string(),
        net: net.to_string(),
        fingerprint: String::new(),
        xpub: xpub.to_string(),
        path: fmt_account_path(&account_path(main)),
        last_follow: None,
    });
    Ok(json!({ "id": id, "fingerprint": "", "account_fp": acct_fp, "net": net }))
}

pub fn follow_list_json(f: &FollowCache) -> Value {
    json!({
        "at": f.at,
        "balance": f.balance,
        "pending": f.pending,
        "used_count": f.used.len(),
        "next": f.next,
        "next_index": f.next_index,
    })
}

pub fn follow_summary_json(f: &FollowCache) -> Value {
    json!({
        "at": f.at,
        "balance": f.balance,
        "pending": f.pending,
        "used_count": f.used.len(),
        "used": f.used,
        "next": f.next,
        "next_index": f.next_index,
        "explorer": f.explorer,
    })
}

pub fn list_items(secrets: &SecretState) -> Value {
    let mut items = Vec::new();
    for s in &secrets.testnet_seeds {
        items.push(json!({
            "id": s.id,
            "kind": "seed",
            "label": s.label,
            "net": s.net,
            "fp": s.fingerprint,
            "nwords": s.nwords,
            "xpub": s.xpub,
            "path": s.path,
            "followed": s.last_follow.as_ref().map(follow_list_json),
        }));
    }
    for w in &secrets.watch_xpubs {
        items.push(json!({
            "id": w.id,
            "kind": "watch",
            "label": w.label,
            "net": w.net,
            "fp": w.fingerprint,
            "xpub": w.xpub,
            "path": w.path,
            "followed": w.last_follow.as_ref().map(follow_list_json),
        }));
    }
    json!({ "items": items })
}

fn find_item_xpub(secrets: &SecretState, id: &str) -> Result<(Xpub, String, String, String, bool)> {
    if let Some(s) = secrets.testnet_seeds.iter().find(|s| s.id == id) {
        let x = Xpub::from_str(&s.xpub)?;
        return Ok((x, s.net.clone(), s.fingerprint.clone(), s.path.clone(), false));
    }
    if let Some(w) = secrets.watch_xpubs.iter().find(|w| w.id == id) {
        let x = Xpub::from_str(&w.xpub)?;
        return Ok((x, w.net.clone(), String::new(), w.path.clone(), true));
    }
    bail!("unknown seed/watch id: {id}")
}

pub fn get_xpub(secrets: &SecretState, id: &str) -> Result<Value> {
    let (xpub, net, fp, path, is_watch) = find_item_xpub(secrets, id)?;
    let zpub = slip132(&xpub);
    let desc = descriptor_for(&xpub, if is_watch { None } else { Some(fp.as_str()) }, &path);
    Ok(json!({
        "xpub": xpub.to_string(),
        "zpub": zpub,
        "descriptor": desc,
        "path": path,
        "fp": if is_watch { "" } else { fp.as_str() },
        "net": net,
    }))
}

pub fn get_words(secrets: &SecretState, id: &str) -> Result<Value> {
    let s = secrets
        .testnet_seeds
        .iter()
        .find(|s| s.id == id)
        .ok_or_else(|| anyhow!("no stored seed words for {id}"))?;
    let words: Vec<&str> = s.mnemonic.split_whitespace().collect();
    Ok(json!({
        "id": s.id,
        "net": s.net,
        "fingerprint": s.fingerprint,
        "words": words,
    }))
}

fn derive_addr(xpub: &Xpub, main: bool, chain: u32, index: u32) -> Result<String> {
    if chain > 1 {
        bail!("chain must be 0 (receive) or 1 (change)");
    }
    let secp = Secp256k1::verification_only();
    let child = xpub.derive_pub(
        &secp,
        &[
            ChildNumber::from_normal_idx(chain)?,
            ChildNumber::from_normal_idx(index)?,
        ],
    )?;
    let cpk = bitcoin::CompressedPublicKey(child.public_key);
    let network = if main {
        Network::Bitcoin
    } else {
        Network::Testnet
    };
    Ok(Address::p2wpkh(&cpk, network).to_string())
}

pub fn derive_addresses(
    secrets: &SecretState,
    id: &str,
    chain: u32,
    from: u32,
    count: u32,
) -> Result<Value> {
    let count = count.min(50);
    let (xpub, net, _, path, _) = find_item_xpub(secrets, id)?;
    let main = net == "main";
    let base = if path.starts_with("m/") {
        path
    } else {
        format!("m/{path}")
    };
    let mut addrs = Vec::with_capacity(count as usize);
    for i in from..from.saturating_add(count) {
        addrs.push(json!({
            "chain": chain,
            "i": i,
            "path": format!("{base}/{chain}/{i}"),
            "address": derive_addr(&xpub, main, chain, i)?,
        }));
    }
    Ok(json!({ "addresses": addrs, "chain": chain, "net": net }))
}

pub fn delete_item(secrets: &mut SecretState, id: &str) -> Result<Value> {
    let before = secrets.testnet_seeds.len() + secrets.watch_xpubs.len();
    secrets.testnet_seeds.retain(|s| s.id != id);
    secrets.watch_xpubs.retain(|w| w.id != id);
    let after = secrets.testnet_seeds.len() + secrets.watch_xpubs.len();
    if before == after {
        bail!("unknown seed/watch id: {id}");
    }
    Ok(json!({ "deleted": id }))
}

pub fn get_followed(secrets: &SecretState, id: &str) -> Result<Value> {
    if let Some(s) = secrets.testnet_seeds.iter().find(|s| s.id == id) {
        return Ok(match s.last_follow {
            Some(ref f) => follow_summary_json(f),
            None => json!({ "never": true }),
        });
    }
    if let Some(w) = secrets.watch_xpubs.iter().find(|w| w.id == id) {
        return Ok(match w.last_follow {
            Some(ref f) => follow_summary_json(f),
            None => json!({ "never": true }),
        });
    }
    bail!("unknown seed/watch id: {id}")
}

pub fn store_follow(secrets: &mut SecretState, id: &str, cache: FollowCache) {
    if let Some(s) = secrets.testnet_seeds.iter_mut().find(|s| s.id == id) {
        s.last_follow = Some(cache.clone());
    }
    if let Some(w) = secrets.watch_xpubs.iter_mut().find(|w| w.id == id) {
        w.last_follow = Some(cache);
    }
}

#[derive(Debug, Default)]
pub struct FollowProgress {
    pub running: bool,
    pub asked: u32,
    pub chain: u32,
    pub index: u32,
    pub result: Option<FollowCache>,
    pub error: Option<String>,
}

pub struct FollowJob {
    pub id: String,
    pub state: Arc<Mutex<FollowProgress>>,
    handle: tokio::task::JoinHandle<()>,
}

impl Drop for FollowJob {
    fn drop(&mut self) {
        self.handle.abort();
    }
}

/// Paced Esplora address lookup: 700 ms between requests (overridable via CS_ESPLORA_PACE_MS),
/// 3/6/12/24 s exponential backoff on HTTP 429, and up to 2 retries on transient errors.
async fn esplora_addr(
    client: &reqwest::Client,
    base: &str,
    addr: &str,
    pace_ms: u64,
) -> Result<(u64, i64, u64)> {
    let url = format!("{}/address/{addr}", base.trim_end_matches('/'));
    let mut wait_s: u64 = 3;
    let mut tries: u32 = 0;
    let v: Value = loop {
        if pace_ms > 0 {
            tokio::time::sleep(Duration::from_millis(pace_ms)).await;
        }
        let r = client.get(&url).send().await;
        match r {
            Ok(resp) if resp.status().as_u16() == 429 && wait_s <= 24 => {
                let dur = if pace_ms == 0 {
                    Duration::from_millis(wait_s * 10)
                } else {
                    Duration::from_secs(wait_s)
                };
                tokio::time::sleep(dur).await;
                wait_s *= 2;
            }
            Ok(resp) => {
                if !resp.status().is_success() {
                    bail!("explorer returned HTTP {}", resp.status());
                }
                break resp.json::<Value>().await?;
            }
            Err(_) if tries < 2 => {
                tries += 1;
            }
            Err(e) => return Err(e.into()),
        }
    };
    let c_fund = v["chain_stats"]["funded_txo_sum"].as_u64().unwrap_or(0);
    let c_spent = v["chain_stats"]["spent_txo_sum"].as_u64().unwrap_or(0);
    let c_txs = v["chain_stats"]["tx_count"].as_u64().unwrap_or(0);
    let m_fund = v["mempool_stats"]["funded_txo_sum"].as_u64().unwrap_or(0);
    let m_spent = v["mempool_stats"]["spent_txo_sum"].as_u64().unwrap_or(0);
    let m_txs = v["mempool_stats"]["tx_count"].as_u64().unwrap_or(0);
    let bal = c_fund.saturating_sub(c_spent);
    let pend = (m_fund as i64) - (m_spent as i64);
    Ok((bal, pend, c_txs + m_txs))
}

pub async fn run_follow_scan(
    xpub: Xpub,
    net: String,
    progress: Option<Arc<Mutex<FollowProgress>>>,
) -> Result<FollowCache> {
    let main = net == "main";
    let explorer = if main {
        std::env::var("CS_ESPLORA_MAIN")
            .unwrap_or_else(|_| "https://mempool.space/api".to_string())
    } else {
        std::env::var("CS_ESPLORA_TEST")
            .unwrap_or_else(|_| "https://mempool.space/testnet4/api".to_string())
    };
    let pace_ms = std::env::var("CS_ESPLORA_PACE_MS")
        .ok()
        .and_then(|s| s.parse::<u64>().ok())
        .unwrap_or(700);
    let client = reqwest::Client::builder()
        .timeout(Duration::from_secs(10))
        .build()?;

    let mut balance: u64 = 0;
    let mut pending: i64 = 0;
    let mut used = Vec::new();
    let mut next_recv = String::new();
    let mut next_recv_index: u32 = 0;
    let mut asked: u32 = 0;

    for (chain, gap_limit) in [(0u32, 20u32), (1u32, 10u32)] {
        let mut gap = 0u32;
        let mut i = 0u32;
        while gap < gap_limit && i < 1000 {
            let addr = derive_addr(&xpub, main, chain, i)?;
            let (bal, pend, txs) = esplora_addr(&client, &explorer, &addr, pace_ms).await?;
            asked += 1;
            if let Some(ref st) = progress {
                if let Ok(mut g) = st.lock() {
                    g.asked = asked;
                    g.chain = chain;
                    g.index = i;
                }
            }
            if txs > 0 {
                balance = balance.saturating_add(bal);
                pending += pend;
                used.push(FollowAddress {
                    chain,
                    index: i,
                    address: addr,
                    balance: bal,
                    txs,
                });
                gap = 0;
            } else {
                if chain == 0 && next_recv.is_empty() {
                    next_recv = addr;
                    next_recv_index = i;
                }
                gap += 1;
            }
            i += 1;
        }
    }
    if next_recv.is_empty() {
        next_recv = derive_addr(&xpub, main, 0, 0)?;
        next_recv_index = 0;
    }

    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    Ok(FollowCache {
        at: now,
        balance,
        pending,
        used,
        next: next_recv,
        next_index: next_recv_index,
        explorer,
    })
}

/// Start a non-blocking background Esplora scan so the vault IPC loop stays responsive.
pub fn start_follow_job(secrets: &SecretState, id: &str) -> Result<FollowJob> {
    let (xpub, net, _, _, _) = find_item_xpub(secrets, id)?;
    let state = Arc::new(Mutex::new(FollowProgress {
        running: true,
        asked: 0,
        chain: 0,
        index: 0,
        result: None,
        error: None,
    }));
    let st_bg = Arc::clone(&state);
    let handle = tokio::spawn(async move {
        let res = run_follow_scan(xpub, net, Some(Arc::clone(&st_bg))).await;
        if let Ok(mut g) = st_bg.lock() {
            g.running = false;
            match res {
                Ok(cache) => g.result = Some(cache),
                Err(e) => g.error = Some(format!("{e:#}")),
            }
        }
    });
    Ok(FollowJob {
        id: id.to_string(),
        state,
        handle,
    })
}

/// Online Esplora scan for a watch-only xpub or testnet seed (gap 20 receive, 10 change).
pub async fn follow_item(secrets: &mut SecretState, id: &str) -> Result<FollowCache> {
    let (xpub, net, _, _, _) = find_item_xpub(secrets, id)?;
    let cache = run_follow_scan(xpub, net, None).await?;
    store_follow(secrets, id, cache.clone());
    Ok(cache)
}
