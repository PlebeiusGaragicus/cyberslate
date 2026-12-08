//! At-rest vault encryption:
//! - Passphrase: >= 5 BIP-39 words (6 default) + optional extra ASCII word.
//! - KDF: Argon2id (default 64 MiB, t=2, p=1; ~2.75 s on Basic 2024 Cortex-A7; overridable via CS_VAULT_KDF_FAST=1).
//! - Master key wrapping: random 32-byte master key wrapped under the KDF key with XChaCha20-Poly1305.
//! - Vault file (`vault.enc`): magic "CSVAULT1" + u32 LE header length + JSON header + XChaCha20-Poly1305 ciphertext.
//! - Atomic writes (0600 temp file + fsync + rename) and zero-overwrite wipe.

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;

use anyhow::{anyhow, bail, Result};
use argon2::{Algorithm, Argon2, Params, Version};
use bip39::Language;
use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{XChaCha20Poly1305, XNonce};
use serde::{Deserialize, Serialize};
use zeroize::Zeroizing;

pub const VAULT_MAGIC: &[u8; 8] = b"CSVAULT1";
pub const MIN_PASSPHRASE_WORDS: usize = 5;
const AAD_MK: &[u8] = b"CSVAULT1:mk";
const AAD_DATA: &[u8] = b"CSVAULT1:data";

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct KdfParams {
    pub alg: String,
    pub m_kib: u32,
    pub t_cost: u32,
    pub p_cost: u32,
    pub salt_hex: String,
}

impl KdfParams {
    pub fn generate_default() -> Result<Self> {
        let mut salt = [0u8; 16];
        getrandom::getrandom(&mut salt).map_err(|e| anyhow!("getrandom failed: {e}"))?;
        let fast = std::env::var_os("CS_VAULT_KDF_FAST").is_some();
        let (m_kib, t_cost, p_cost) = if fast {
            (4096, 1, 1)
        } else {
            let m = std::env::var("CS_VAULT_KDF_MIB")
                .ok()
                .and_then(|s| s.parse::<u32>().ok())
                .map(|mb| mb.clamp(16, 256) * 1024)
                .unwrap_or(65_536);
            let t = std::env::var("CS_VAULT_KDF_T")
                .ok()
                .and_then(|s| s.parse::<u32>().ok())
                .map(|v| v.clamp(1, 8))
                .unwrap_or(2);
            (m, t, 1)
        };
        Ok(Self {
            alg: "argon2id".to_string(),
            m_kib,
            t_cost,
            p_cost,
            salt_hex: hex::encode(salt),
        })
    }

    pub fn derive_key(&self, passphrase: &[u8]) -> Result<Zeroizing<[u8; 32]>> {
        if self.alg != "argon2id" {
            bail!("unsupported KDF algorithm: {}", self.alg);
        }
        let salt = hex::decode(&self.salt_hex).map_err(|_| anyhow!("bad KDF salt"))?;
        if salt.len() < 8 {
            bail!("KDF salt too short");
        }
        let params = Params::new(self.m_kib, self.t_cost, self.p_cost, Some(32))
            .map_err(|e| anyhow!("invalid Argon2id params: {e}"))?;
        let a2 = Argon2::new(Algorithm::Argon2id, Version::V0x13, params);
        let mut out = Zeroizing::new([0u8; 32]);
        a2.hash_password_into(passphrase, &salt, out.as_mut())
            .map_err(|e| anyhow!("Argon2id failed: {e}"))?;
        Ok(out)
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct VaultHeader {
    pub version: u32,
    pub kdf: KdfParams,
    pub wrap_nonce_hex: String,
    pub wrapped_mk_hex: String,
    pub data_nonce_hex: String,
}

pub struct EncryptedVault {
    pub header: VaultHeader,
    pub master_key: Zeroizing<[u8; 32]>,
}

/// Normalize BIP-39 passphrase words + optional extra ASCII word.
/// When `enforce_policy` is true (init / change_passphrase), requires >= 5 valid BIP-39 words.
pub fn normalize_passphrase(
    words: &[String],
    extra: Option<&str>,
    enforce_policy: bool,
) -> Result<Zeroizing<Vec<u8>>> {
    let cleaned: Vec<String> = words
        .iter()
        .map(|w| w.trim().to_ascii_lowercase())
        .filter(|w| !w.is_empty())
        .collect();
    if enforce_policy {
        if cleaned.len() < MIN_PASSPHRASE_WORDS {
            bail!(
                "passphrase needs at least {} BIP-39 words (got {})",
                MIN_PASSPHRASE_WORDS,
                cleaned.len()
            );
        }
        for w in &cleaned {
            if Language::English.find_word(w).is_none() {
                bail!("not a BIP-39 word: {w}");
            }
        }
    } else if cleaned.is_empty() {
        bail!("passphrase is empty");
    }
    let mut joined = cleaned.join(" ").into_bytes();
    if let Some(ex) = extra {
        if !ex.is_empty() {
            joined.push(0x1f);
            joined.extend_from_slice(ex.as_bytes());
        }
    }
    Ok(Zeroizing::new(joined))
}

fn random_bytes<const N: usize>() -> Result<[u8; N]> {
    let mut buf = [0u8; N];
    getrandom::getrandom(&mut buf).map_err(|e| anyhow!("getrandom failed: {e}"))?;
    Ok(buf)
}

fn wrap_master_key(
    kdf: &KdfParams,
    passphrase: &[u8],
    master_key: &[u8; 32],
) -> Result<(String, String)> {
    let kek = kdf.derive_key(passphrase)?;
    let cipher = XChaCha20Poly1305::new((&*kek).into());
    let nonce = random_bytes::<24>()?;
    let ct = cipher
        .encrypt(
            XNonce::from_slice(&nonce),
            Payload {
                msg: master_key.as_slice(),
                aad: AAD_MK,
            },
        )
        .map_err(|_| anyhow!("master key wrap failed"))?;
    Ok((hex::encode(nonce), hex::encode(ct)))
}

fn unwrap_master_key(header: &VaultHeader, passphrase: &[u8]) -> Result<Zeroizing<[u8; 32]>> {
    let kek = header.kdf.derive_key(passphrase)?;
    let cipher = XChaCha20Poly1305::new((&*kek).into());
    let nonce = hex::decode(&header.wrap_nonce_hex).map_err(|_| anyhow!("bad wrap nonce"))?;
    let wrapped = hex::decode(&header.wrapped_mk_hex).map_err(|_| anyhow!("bad wrapped key"))?;
    if nonce.len() != 24 {
        bail!("bad wrap nonce length");
    }
    let pt = cipher
        .decrypt(
            XNonce::from_slice(&nonce),
            Payload {
                msg: &wrapped,
                aad: AAD_MK,
            },
        )
        .map_err(|_| anyhow!("wrong passphrase"))?;
    if pt.len() != 32 {
        bail!("corrupt master key length");
    }
    let mut mk = Zeroizing::new([0u8; 32]);
    mk.copy_from_slice(&pt);
    Ok(mk)
}

/// Create a fresh encrypted vault with a random 32-byte master key.
pub fn create_vault(passphrase: &[u8], plaintext: &[u8]) -> Result<(EncryptedVault, Vec<u8>)> {
    let kdf = KdfParams::generate_default()?;
    let mk = Zeroizing::new(random_bytes::<32>()?);
    let (wrap_nonce_hex, wrapped_mk_hex) = wrap_master_key(&kdf, passphrase, &mk)?;
    let header = VaultHeader {
        version: 1,
        kdf,
        wrap_nonce_hex,
        wrapped_mk_hex,
        data_nonce_hex: String::new(),
    };
    let mut ev = EncryptedVault {
        header,
        master_key: mk,
    };
    let blob = ev.seal(plaintext)?;
    Ok((ev, blob))
}

/// Decrypt an existing `vault.enc` blob with the given passphrase.
pub fn open_vault(blob: &[u8], passphrase: &[u8]) -> Result<(EncryptedVault, Zeroizing<Vec<u8>>)> {
    if blob.len() < 12 || &blob[..8] != VAULT_MAGIC {
        bail!("not a CyberSlate vault file");
    }
    let hlen = u32::from_le_bytes(blob[8..12].try_into().unwrap()) as usize;
    if hlen == 0 || hlen > 65_536 || blob.len() < 12 + hlen {
        bail!("corrupt vault header");
    }
    let header: VaultHeader =
        serde_json::from_slice(&blob[12..12 + hlen]).map_err(|_| anyhow!("invalid vault header"))?;
    if header.version != 1 {
        bail!("unsupported vault version {}", header.version);
    }
    let mk = unwrap_master_key(&header, passphrase)?;
    let data_nonce = hex::decode(&header.data_nonce_hex).map_err(|_| anyhow!("bad data nonce"))?;
    if data_nonce.len() != 24 {
        bail!("bad data nonce length");
    }
    let cipher = XChaCha20Poly1305::new((&*mk).into());
    let pt = cipher
        .decrypt(
            XNonce::from_slice(&data_nonce),
            Payload {
                msg: &blob[12 + hlen..],
                aad: AAD_DATA,
            },
        )
        .map_err(|_| anyhow!("vault payload authentication failed"))?;
    Ok((
        EncryptedVault {
            header,
            master_key: mk,
        },
        Zeroizing::new(pt),
    ))
}

impl EncryptedVault {
    /// Re-encrypt `plaintext` with a fresh 24-byte random nonce under the existing master key.
    pub fn seal(&mut self, plaintext: &[u8]) -> Result<Vec<u8>> {
        let data_nonce = random_bytes::<24>()?;
        let cipher = XChaCha20Poly1305::new((&*self.master_key).into());
        let ct = cipher
            .encrypt(
                XNonce::from_slice(&data_nonce),
                Payload {
                    msg: plaintext,
                    aad: AAD_DATA,
                },
            )
            .map_err(|_| anyhow!("vault encryption failed"))?;
        self.header.data_nonce_hex = hex::encode(data_nonce);
        let hdr = serde_json::to_vec(&self.header)?;
        let mut out = Vec::with_capacity(12 + hdr.len() + ct.len());
        out.extend_from_slice(VAULT_MAGIC);
        out.extend_from_slice(&(hdr.len() as u32).to_le_bytes());
        out.extend_from_slice(&hdr);
        out.extend_from_slice(&ct);
        Ok(out)
    }

    /// Re-wrap the existing master key under a new passphrase (fresh salt & wrap nonce).
    pub fn rewrap(&mut self, new_passphrase: &[u8]) -> Result<()> {
        let kdf = KdfParams::generate_default()?;
        let (wrap_nonce_hex, wrapped_mk_hex) = wrap_master_key(&kdf, new_passphrase, &self.master_key)?;
        self.header.kdf = kdf;
        self.header.wrap_nonce_hex = wrap_nonce_hex;
        self.header.wrapped_mk_hex = wrapped_mk_hex;
        Ok(())
    }
}

/// Progressive wrong-passphrase delay in seconds (attempts 1..=10+).
pub fn backoff_secs(failed_attempts: u32) -> u64 {
    match failed_attempts {
        0 | 1 => 0,
        2 => 2,
        3 => 5,
        4 => 15,
        5 => 30,
        6 => 60,
        7 => 120,
        8 => 300,
        _ => 600,
    }
}

/// Write bytes atomically with mode 0600, fsyncing file and parent directory.
pub fn write_atomic_0600(path: &Path, data: &[u8]) -> Result<()> {
    let parent = path.parent().ok_or_else(|| anyhow!("path has no parent"))?;
    fs::create_dir_all(parent)?;
    let tmp = parent.join(format!(
        ".{}.{}.tmp",
        path.file_name().and_then(|n| n.to_str()).unwrap_or("vault"),
        std::process::id()
    ));
    let mut f = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .mode(0o600)
        .open(&tmp)?;
    f.write_all(data)?;
    f.sync_all()?;
    drop(f);
    fs::rename(&tmp, path)?;
    if let Ok(dir) = fs::File::open(parent) {
        let _ = dir.sync_all();
    }
    Ok(())
}

/// Best-effort zero-overwrite and delete of a file (used for wiping RAM tmpfs db or wiped vault).
pub fn secure_wipe_file(path: &Path) {
    if let Ok(meta) = fs::metadata(path) {
        let len = meta.len() as usize;
        if len > 0 {
            if let Ok(mut f) = OpenOptions::new().write(true).open(path) {
                let zeros = vec![0u8; len.min(65_536)];
                let mut left = len;
                while left > 0 {
                    let chunk = left.min(zeros.len());
                    if f.write_all(&zeros[..chunk]).is_err() {
                        break;
                    }
                    left -= chunk;
                }
                let _ = f.sync_all();
            }
        }
    }
    let _ = fs::remove_file(path);
}
