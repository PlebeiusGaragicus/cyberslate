//! Bitcoin Seeds mechanics (BIP-39 / BIP-84):
//! - Wordlist, random generation, SeedSigner-compatible dice (50/99 rolls) & coin flips (128/256 bits),
//!   final-word checksum calculator, mnemonic check.
//! - HARD SECURITY RULE: mainnet Bitcoin seed words are NEVER stored in the vault.
//!   - Testnet seed words may be saved inside the encrypted vault.
//!   - Watch-only xpubs (xpub/ypub/zpub mainnet, tpub/upub/vpub testnet) may be saved on any network.
//!   - Mainnet seed generation runs ephemerally (returned once to a trusted C screen to write down, never saved).

use std::str::FromStr;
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

pub fn check_words(words: &[String]) -> Result<Value> {
    let m = parse_mnemonic(words)?;
    let seed = m.to_seed_normalized("");
    let secp = Secp256k1::new();
    let xpriv = Xpriv::new_master(Network::Testnet, &seed)?;
    let fp = xpriv.fingerprint(&secp).to_string();
    Ok(json!({
        "valid": true,
        "fingerprint": fp,
        "nwords": m.word_count(),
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
    let desc = format!("wpkh([{fp}/{}]{xpub}/<0;1>/*)", path_str.trim_start_matches("m/"));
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
pub fn add_watch_xpub(secrets: &mut SecretState, label: &str, xpub_str: &str) -> Result<Value> {
    let xpub = parse_xpub(xpub_str)?;
    let main = xpub.network == NetworkKind::Main;
    let net = if main { "main" } else { "test" };
    let fp = xpub.fingerprint().to_string();
    let id = format!("w-{fp}");
    secrets.watch_xpubs.retain(|w| w.id != id);
    secrets.watch_xpubs.push(WatchedXpub {
        id: id.clone(),
        label: label.trim().to_string(),
        net: net.to_string(),
        fingerprint: fp.clone(),
        xpub: xpub.to_string(),
        path: fmt_account_path(&account_path(main)),
        last_follow: None,
    });
    Ok(json!({ "id": id, "fingerprint": fp, "net": net }))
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

fn find_item_xpub(secrets: &SecretState, id: &str) -> Result<(Xpub, String, String, String)> {
    if let Some(s) = secrets.testnet_seeds.iter().find(|s| s.id == id) {
        let x = Xpub::from_str(&s.xpub)?;
        return Ok((x, s.net.clone(), s.fingerprint.clone(), s.path.clone()));
    }
    if let Some(w) = secrets.watch_xpubs.iter().find(|w| w.id == id) {
        let x = Xpub::from_str(&w.xpub)?;
        return Ok((x, w.net.clone(), w.fingerprint.clone(), w.path.clone()));
    }
    bail!("unknown seed/watch id: {id}")
}

pub fn get_xpub(secrets: &SecretState, id: &str) -> Result<Value> {
    let (xpub, net, fp, path) = find_item_xpub(secrets, id)?;
    let zpub = slip132(&xpub);
    let desc = format!(
        "wpkh([{fp}/{}]{xpub}/<0;1>/*)",
        path.trim_start_matches("m/")
    );
    Ok(json!({
        "xpub": xpub.to_string(),
        "zpub": zpub,
        "descriptor": desc,
        "path": path,
        "fp": fp,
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
    let (xpub, net, _, path) = find_item_xpub(secrets, id)?;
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

/// Online Esplora scan for a watch-only xpub or testnet seed (gap 20 receive, 10 change).
pub async fn follow_item(secrets: &mut SecretState, id: &str) -> Result<FollowCache> {
    let (xpub, net, _, _) = find_item_xpub(secrets, id)?;
    let main = net == "main";
    let explorer = if main {
        std::env::var("CS_ESPLORA_MAIN")
            .unwrap_or_else(|_| "https://mempool.space/api".to_string())
    } else {
        std::env::var("CS_ESPLORA_TEST")
            .unwrap_or_else(|_| "https://mempool.space/testnet4/api".to_string())
    };
    let client = reqwest::Client::builder()
        .timeout(Duration::from_secs(15))
        .build()?;

    let mut balance: u64 = 0;
    let mut pending: i64 = 0;
    let mut used = Vec::new();
    let mut next_recv = String::new();
    let mut next_recv_index: u32 = 0;

    for (chain, gap_limit) in [(0u32, 20u32), (1u32, 10u32)] {
        let mut gap = 0u32;
        let mut i = 0u32;
        while gap < gap_limit && i < 200 {
            let addr = derive_addr(&xpub, main, chain, i)?;
            let url = format!("{}/address/{addr}", explorer.trim_end_matches('/'));
            let mut resp_json: Option<Value> = None;
            for attempt in 0..3 {
                let r = client.get(&url).send().await?;
                if r.status().as_u16() == 429 {
                    tokio::time::sleep(Duration::from_millis(800 * (attempt + 1))).await;
                    continue;
                }
                if !r.status().is_success() {
                    bail!("explorer returned HTTP {}", r.status());
                }
                resp_json = Some(r.json::<Value>().await?);
                break;
            }
            let v = resp_json.ok_or_else(|| anyhow!("explorer rate-limited"))?;
            let c_fund = v["chain_stats"]["funded_txo_sum"].as_u64().unwrap_or(0);
            let c_spent = v["chain_stats"]["spent_txo_sum"].as_u64().unwrap_or(0);
            let c_txs = v["chain_stats"]["tx_count"].as_u64().unwrap_or(0);
            let m_fund = v["mempool_stats"]["funded_txo_sum"].as_u64().unwrap_or(0);
            let m_spent = v["mempool_stats"]["spent_txo_sum"].as_u64().unwrap_or(0);
            let m_txs = v["mempool_stats"]["tx_count"].as_u64().unwrap_or(0);

            if c_txs > 0 || m_txs > 0 {
                let bal = c_fund.saturating_sub(c_spent);
                balance = balance.saturating_add(bal);
                pending += (m_fund as i64) - (m_spent as i64);
                used.push(FollowAddress {
                    chain,
                    index: i,
                    address: addr,
                    balance: bal,
                    txs: c_txs + m_txs,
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
    let cache = FollowCache {
        at: now,
        balance,
        pending,
        used,
        next: next_recv,
        next_index: next_recv_index,
        explorer,
    };
    if let Some(s) = secrets.testnet_seeds.iter_mut().find(|s| s.id == id) {
        s.last_follow = Some(cache.clone());
    }
    if let Some(w) = secrets.watch_xpubs.iter_mut().find(|w| w.id == id) {
        w.last_follow = Some(cache.clone());
    }
    Ok(cache)
}
