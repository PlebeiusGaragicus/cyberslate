use std::collections::BTreeMap;
use std::str::FromStr;

use cdk::amount::Amount;
use cdk::dhke::{blind_message, hash_e, sign_message, unblind_message};
use cdk::mint_url::MintUrl;
use cdk::nuts::{
    Conditions, CurrencyUnit, Id, KeySet, KeySetInfo, Keys, MintInfo, Nuts, Proof, ProofDleq,
    PublicKey, SecretKey, SpendingConditions, Token,
};
use cdk::secret::Secret;
use cdk::SECP256K1;
use serde_json::json;

use crate::crypto::{create_vault, normalize_passphrase, open_vault};
use crate::mock::MockVault;
use crate::protocol::VaultServer;
use crate::seeds;
use crate::state::{CachedMint, PublicState};
use crate::wallet::{
    check_locked_offline, pick_coins, short_of_change, validate_mint_url, verify_mint_capabilities,
    MAX_RECEIVE_BYTES, MAX_RECEIVE_COINS,
};

struct SyntheticMint {
    url: MintUrl,
    keyset_id: Id,
    keys_secret: BTreeMap<Amount, SecretKey>,
    keys_public: Keys,
    cached: CachedMint,
}

impl SyntheticMint {
    fn new(url_str: &str, nut11: bool, nut12: bool) -> Self {
        let mut sks = BTreeMap::new();
        let mut pks = BTreeMap::new();
        for p in 0..10u32 {
            let amt = Amount::from(1u64 << p);
            let sk = SecretKey::generate();
            pks.insert(amt, sk.public_key());
            sks.insert(amt, sk);
        }
        let keys_public = Keys::new(pks);
        let keyset_id = Id::v1_from_keys(&keys_public);
        let ks_check = KeySet {
            id: keyset_id,
            unit: CurrencyUnit::Sat,
            active: Some(true),
            keys: keys_public.clone(),
            input_fee_ppk: 100,
            final_expiry: None,
        };
        ks_check.verify_id().expect("synthetic keyset ID valid");
        let ks_info = KeySetInfo {
            id: keyset_id,
            unit: CurrencyUnit::Sat,
            active: true,
            input_fee_ppk: 100,
            final_expiry: None,
        };
        let mut keys_map = BTreeMap::new();
        keys_map.insert(keyset_id.to_string(), keys_public.clone());
        let url = MintUrl::from_str(url_str).unwrap();
        let cached = CachedMint {
            url: url.to_string(),
            name: Some("Synthetic Test Mint".to_string()),
            description: None,
            motd: None,
            version: None,
            fee_ppk: 100,
            nut07: true,
            nut09: true,
            nut11,
            nut12,
            keysets: vec![ks_info],
            keys: keys_map,
        };
        Self {
            url,
            keyset_id,
            keys_secret: sks,
            keys_public,
            cached,
        }
    }

    /// Mint a real blind-signed Proof with a cryptographically valid NUT-12 DLEQ proof.
    fn mint_proof(&self, amount_sat: u64, secret: Secret, include_dleq: bool) -> Proof {
        let amt = Amount::from(amount_sat);
        let a_sk = self.keys_secret.get(&amt).expect("power-of-2 amount");
        let a_pk: PublicKey = (*self.keys_public.amount_key(amt).unwrap()).into();

        let (b_prime, r) = blind_message(secret.as_bytes(), None).unwrap();
        let c_prime = sign_message(a_sk, &b_prime).unwrap();
        let c = unblind_message(&c_prime, &r, &a_pk).unwrap();

        let dleq = if include_dleq {
            // NUT-12 DLEQ: r_nonce = random, R1 = r_nonce*G, R2 = r_nonce*B', e = hash_e([R1, R2, A, C']), s = r_nonce + e*a
            let r_nonce = SecretKey::generate();
            let r1 = r_nonce.public_key();
            let r2: PublicKey = b_prime
                .mul_tweak(&SECP256K1, &r_nonce.as_scalar())
                .unwrap()
                .into();
            let e_bytes = hash_e([r1, r2, a_pk, c_prime]);
            let e = SecretKey::from_slice(&e_bytes).unwrap();
            let ea: SecretKey = a_sk.mul_tweak(&e.as_scalar()).unwrap().into();
            let s: SecretKey = r_nonce.add_tweak(&ea.as_scalar()).unwrap().into();
            Some(ProofDleq::new(e, s, r))
        } else {
            None
        };

        let mut proof = Proof::new(amt, self.keyset_id, secret, c);
        proof.dleq = dleq;
        if include_dleq {
            proof.verify_dleq(a_pk).expect("generated DLEQ must verify");
        }
        proof
    }
}

fn temp_dir(tag: &str) -> std::path::PathBuf {
    let mut rnd = [0u8; 6];
    getrandom::getrandom(&mut rnd).unwrap();
    let d = std::env::temp_dir().join(format!(
        "cs-vault-test-{tag}-{}-{}",
        std::process::id(),
        hex::encode(rnd)
    ));
    std::fs::create_dir_all(&d).unwrap();
    d
}

fn test_pass_words() -> Vec<String> {
    ["abandon", "ability", "able", "about", "above", "absent"]
        .iter()
        .map(|s| s.to_string())
        .collect()
}

fn enable_fast_kdf() {
    // Tests run Argon2id at 4 MiB t=1 so the full suite runs in < 1 s.
    std::env::set_var("CS_VAULT_KDF_FAST", "1");
}

#[test]
fn passphrase_policy_and_crypto_roundtrip() {
    enable_fast_kdf();
    // Fewer than 5 BIP-39 words refused
    let four: Vec<String> = test_pass_words()[..4].to_vec();
    assert!(normalize_passphrase(&four, None, true).is_err());
    // Non-BIP-39 word refused
    let mut bad = test_pass_words();
    bad[2] = "notawordxyz".to_string();
    assert!(normalize_passphrase(&bad, None, true).is_err());

    // 6 words + extra ASCII word
    let p1 = normalize_passphrase(&test_pass_words(), Some("Coffee!42"), true).unwrap();
    let (mut ev, blob) = create_vault(&p1, b"secret-cashu-payload").unwrap();

    // Plaintext must not appear in blob
    assert!(!blob.windows(6).any(|w| w == b"secret"));

    // Wrong extra word fails
    let p_wrong = normalize_passphrase(&test_pass_words(), Some("Coffee!43"), false).unwrap();
    assert!(open_vault(&blob, &p_wrong).is_err());

    // Right passphrase succeeds
    let (_, pt) = open_vault(&blob, &p1).unwrap();
    assert_eq!(&*pt, b"secret-cashu-payload");

    // Tampering with ciphertext fails authentication
    let mut tampered = blob.clone();
    let last = tampered.len() - 1;
    tampered[last] ^= 0x01;
    assert!(open_vault(&tampered, &p1).is_err());

    // Rewrap (change passphrase) works without re-encrypting payload logic
    let new_words: Vec<String> = ["zoo", "zero", "zebra", "zone", "youth", "yellow"]
        .iter()
        .map(|s| s.to_string())
        .collect();
    let p2 = normalize_passphrase(&new_words, None, true).unwrap();
    ev.rewrap(&p2).unwrap();
    let blob2 = ev.seal(b"updated-payload").unwrap();
    assert!(open_vault(&blob2, &p1).is_err());
    let (_, pt2) = open_vault(&blob2, &p2).unwrap();
    assert_eq!(&*pt2, b"updated-payload");
}

#[test]
fn mint_url_and_f4_capability_gates() {
    // Non-HTTPS refused (except localhost in test/env)
    assert!(validate_mint_url("http://evil.example").is_err());
    assert!(validate_mint_url("https://testnut.cashu.space").is_ok());

    let make_info = |n7, n9, n11, n12| {
        let mut nuts = Nuts::default();
        nuts.nut07.supported = n7;
        nuts.nut09.supported = n9;
        nuts.nut11.supported = n11;
        nuts.nut12.supported = n12;
        MintInfo::new().nuts(nuts)
    };
    assert!(verify_mint_capabilities(&make_info(true, true, true, true)).is_ok());
    // Missing NUT-11 MUST fail
    assert!(verify_mint_capabilities(&make_info(true, true, false, true)).is_err());
    // Missing NUT-12 MUST fail
    assert!(verify_mint_capabilities(&make_info(true, true, true, false)).is_err());
    // Missing NUT-07 MUST fail
    assert!(verify_mint_capabilities(&make_info(false, true, true, true)).is_err());
    // Missing NUT-09 MUST fail
    assert!(verify_mint_capabilities(&make_info(true, false, true, true)).is_err());
}

#[test]
fn coin_picker_and_short_of_change() {
    let coins = vec![64, 32, 16, 8, 4, 2, 1];
    for target in 1..=127 {
        let ix = pick_coins(&coins, target).expect("exact change");
        let sum: u64 = ix.iter().map(|&i| coins[i]).sum();
        assert_eq!(sum, target);
    }
    assert!(!short_of_change(&coins));
    // Missing 1-sat coin -> short of change
    assert!(short_of_change(&[64, 32, 16, 8, 4, 2]));
    assert!(pick_coins(&[64, 32], 50).is_none());
}

#[test]
fn seeds_vectors_and_mainnet_save_refusal() {
    // SeedSigner official 50x '1' dice vector (SHA-256("1"*50)[..16])
    let dice_50 = "1".repeat(50);
    let w = seeds::dice_words(&dice_50).unwrap();
    assert_eq!(w.len(), 12);
    assert_eq!(
        w.join(" "),
        "diet glad hat rural panther lawsuit act drop gallery urge where fit"
    );

    // Coin flips (128 bits = 12 words, 256 bits = 24 words)
    let f12 = seeds::flips_words(&"0".repeat(128)).unwrap();
    assert_eq!(f12.len(), 12);
    assert!(seeds::check_words(&f12, None).is_ok());
    let f24 = seeds::flips_words(&"1".repeat(256)).unwrap();
    assert_eq!(f24.len(), 24);
    assert!(seeds::check_words(&f24, Some("main")).is_ok());

    // Final-word calculator (11 words -> 128 valid 12th words)
    let (finals, free) = seeds::finals(&w[..11]).unwrap();
    assert_eq!(free, 7);
    assert_eq!(finals.len(), 128);
    assert!(finals.contains(&w[11]));
    let finished = seeds::finish(&w[..11], "0000000").unwrap();
    assert_eq!(finished.len(), 12);
    assert!(seeds::check_words(&finished, None).is_ok());

    // BIP-380 descriptor checksum official Bitcoin Core test vectors
    assert_eq!(seeds::desc_checksum("raw(deadbeef)"), "89f8spxm");
    assert_eq!(
        seeds::desc_checksum("wpkh(02f9308a019258c31049344f85f89d5229b531c845836f99b08601f113bce036f9)"),
        "8zl0zxma"
    );

    // Mainnet seed words MUST NEVER be saved
    let mut secrets = crate::state::SecretState::new(w.join(" "));
    assert!(seeds::save_testnet_seed(&mut secrets, "Main", "main", &w).is_err());
    assert!(secrets.testnet_seeds.is_empty());

    // Testnet seed words ARE saved inside encrypted SecretState, with [fp/84h/1h/0h] + #checksum descriptor
    let saved = seeds::save_testnet_seed(&mut secrets, "Practice", "test", &w).unwrap();
    let sid = saved["id"].as_str().unwrap();
    let seed_xp = seeds::get_xpub(&secrets, sid).unwrap();
    let seed_desc = seed_xp["descriptor"].as_str().unwrap();
    assert!(seed_desc.starts_with("wpkh([") && seed_desc.contains("/84h/1h/0h]"));
    let (body, cksum) = seed_desc.rsplit_once('#').expect("BIP-380 checksum");
    assert_eq!(cksum.len(), 8);
    assert_eq!(seeds::desc_checksum(body), cksum);
    assert_eq!(seeds::get_followed(&secrets, sid).unwrap()["never"], true);

    let addrs = seeds::derive_addresses(&secrets, sid, 0, 0, 3).unwrap();
    assert!(addrs["addresses"][0]["address"]
        .as_str()
        .unwrap()
        .starts_with("tb1q"));

    // Watch-only mainnet xpub IS allowed (spends nothing), derives bc1q addresses,
    // and omits fake master fingerprint origin from its BIP-380 descriptor!
    let main_info = seeds::derive_account_info(&w, "main").unwrap();
    let main_zpub = main_info["zpub"].as_str().unwrap();
    let watched = seeds::add_watch_xpub(&mut secrets, "Coldcard", main_zpub).unwrap();
    let wid = watched["id"].as_str().unwrap();
    assert_eq!(watched["net"], "main");
    let watch_xp = seeds::get_xpub(&secrets, wid).unwrap();
    assert_eq!(watch_xp["fp"], "");
    let watch_desc = watch_xp["descriptor"].as_str().unwrap();
    assert!(watch_desc.starts_with("wpkh(xpub") && !watch_desc.contains('['));
    let (wbody, wck) = watch_desc.rsplit_once('#').expect("watch BIP-380 checksum");
    assert_eq!(wck.len(), 8);
    assert_eq!(seeds::desc_checksum(wbody), wck);

    let main_addrs = seeds::derive_addresses(&secrets, wid, 0, 0, 2).unwrap();
    assert!(main_addrs["addresses"][0]["address"]
        .as_str()
        .unwrap()
        .starts_with("bc1q"));
}

#[tokio::test]
async fn vault_lifecycle_roles_locked_privacy_and_wipe() {
    enable_fast_kdf();
    let data = temp_dir("life-data");
    let work = temp_dir("life-work");
    let mut srv = VaultServer::new(data.clone(), work.clone()).unwrap();

    // App role CANNOT init
    let r = srv
        .handle_line(&json!({
            "id": 1, "role": "app", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], false);

    // Trusted role CAN init
    let r = srv
        .handle_line(&json!({
            "id": 2, "role": "trusted", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], true);
    let words: Vec<String> = r["result"]["words"]
        .as_array()
        .unwrap()
        .iter()
        .map(|v| v.as_str().unwrap().to_string())
        .collect();
    assert_eq!(words.len(), 12);

    // Plaintext seed words MUST NOT exist in vault.enc or public.json
    let vault_bytes = std::fs::read(data.join("vault.enc")).unwrap();
    let pub_bytes = std::fs::read(data.join("public.json")).unwrap();
    let needle = format!("{} {}", words[0], words[1]);
    assert!(!vault_bytes.windows(needle.len()).any(|w| w == needle.as_bytes()));
    assert!(!pub_bytes.windows(needle.len()).any(|w| w == needle.as_bytes()));

    // App role CANNOT call pay_confirm, backup_words, seeds_save_testnet, wipe_vault
    for forbidden in [
        "pay_confirm",
        "pay_amount_confirm",
        "backup_words",
        "change_passphrase",
        "add_mint_confirm",
        "seeds_save_testnet",
        "seeds_show_words",
        "wipe_vault",
    ] {
        let rr = srv
            .handle_line(&json!({ "id": 3, "role": "app", "cmd": forbidden, "args": {} }).to_string())
            .await;
        assert_eq!(rr["ok"], false, "app role must not execute {forbidden}");
    }

    // Trusted role confirms backup -> arms wipe_after = 10
    let r = srv
        .handle_line(&json!({ "id": 4, "role": "trusted", "cmd": "backup_verified", "args": {} }).to_string())
        .await;
    assert_eq!(r["ok"], true);
    assert_eq!(r["result"]["wipe_after"], 10);

    // Lock the vault: RAM redb file wiped, app role sees NO balance/history
    let r = srv
        .handle_line(&json!({ "id": 5, "role": "app", "cmd": "lock", "args": {} }).to_string())
        .await;
    assert_eq!(r["ok"], true);
    assert!(!work.join("wallet.redb").exists());

    let st = srv
        .handle_line(&json!({ "id": 6, "role": "app", "cmd": "status", "args": {} }).to_string())
        .await;
    assert_eq!(st["result"]["locked"], true);
    assert!(st["result"].get("balance").is_none());

    for locked_cmd in ["summary", "history", "seeds_list"] {
        let lr = srv
            .handle_line(&json!({ "id": 7, "role": "app", "cmd": locked_cmd, "args": {} }).to_string())
            .await;
        assert_eq!(lr["ok"], false, "{locked_cmd} must fail while locked");
    }

    // Unlock with right passphrase works
    let u = srv
        .handle_line(&json!({
            "id": 8, "role": "trusted", "cmd": "unlock",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(u["ok"], true);
    assert_eq!(u["result"]["locked"], false);

    // Lock again and trigger 10 wrong passphrases -> vault auto-wipes
    srv.lock_now().unwrap();
    let bad_words: Vec<String> = ["zoo", "zoo", "zoo", "zoo", "zoo", "zoo"]
        .iter()
        .map(|s| s.to_string())
        .collect();
    for attempt in 1..=10 {
        // Clear backoff timestamp in test to exercise all 10 attempts immediately
        srv.test_public_mut().locked_until = 0;
        let wr = srv
            .handle_line(&json!({
                "id": 100 + attempt, "role": "trusted", "cmd": "unlock",
                "args": { "passphrase_words": bad_words }
            }).to_string())
            .await;
        assert_eq!(wr["ok"], false);
        if attempt < 10 {
            assert!(srv.is_initialized());
        } else {
            assert!(!srv.is_initialized(), "vault must wipe on 10th wrong attempt");
            assert!(!data.join("vault.enc").exists());
        }
    }

    let _ = std::fs::remove_dir_all(&data);
    let _ = std::fs::remove_dir_all(&work);
}

#[tokio::test]
async fn k1_f4_f5_offline_receive_refusal_matrix_while_locked() {
    enable_fast_kdf();
    let data = temp_dir("k1-data");
    let work = temp_dir("k1-work");
    let mut srv = VaultServer::new(data.clone(), work.clone()).unwrap();

    // Initialize vault (generates 20 NUT-13 P2PK pubkeys in public.json)
    let r = srv
        .handle_line(&json!({
            "id": 1, "role": "trusted", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], true);

    // Register a synthetic mint with NUT-11 & NUT-12 supported
    let mint = SyntheticMint::new("https://mint.example.test", true, true);
    srv.test_insert_cached_mint(mint.cached.clone());

    // Lock the vault! Offline receiving MUST work while locked.
    srv.lock_now().unwrap();
    assert!(!srv.is_unlocked());

    // Ask for a payment request while LOCKED -> rotates a fresh NUT-13 pubkey
    let req1 = srv
        .handle_line(&json!({
            "id": 2, "role": "app", "cmd": "request",
            "args": { "mint": "https://mint.example.test", "amount": 64, "url": "http://10.42.0.1/pay" }
        }).to_string())
        .await;
    assert_eq!(req1["ok"], true);
    let our_pk1 = PublicKey::from_str(req1["result"]["pubkey"].as_str().unwrap()).unwrap();

    // Second request rotates to a DIFFERENT NUT-13 pubkey
    let req2 = srv
        .handle_line(&json!({
            "id": 3, "role": "app", "cmd": "request",
            "args": { "mint": "https://mint.example.test", "amount": 32, "url": "http://10.42.0.1/pay" }
        }).to_string())
        .await;
    assert_eq!(req2["ok"], true);
    let our_pk2 = PublicKey::from_str(req2["result"]["pubkey"].as_str().unwrap()).unwrap();
    assert_ne!(our_pk1, our_pk2, "each payment request must use a fresh NUT-13 pubkey");

    // Any-amount request (amount == 0) omits the NUT-18 amount field
    let req_any = srv
        .handle_line(&json!({
            "id": 301, "role": "app", "cmd": "request",
            "args": { "mint": "https://mint.example.test", "amount": 0, "url": "http://10.42.0.1/pay" }
        }).to_string())
        .await;
    assert_eq!(req_any["ok"], true);
    let parsed_any = cdk::nuts::nut18::PaymentRequest::from_str(req_any["result"]["request"].as_str().unwrap()).unwrap();
    assert!(parsed_any.amount.is_none(), "amount=0 request must omit NUT-18 amount");

    // Helper: make a P2PK secret with optional Conditions
    let p2pk_secret = |pk: PublicKey, conds: Option<Conditions>| -> Secret {
        let sc = SpendingConditions::new_p2pk(pk, conds);
        sc.try_into().unwrap()
    };

    // 1. VALID P2PK-locked coin with valid DLEQ -> ACCEPTED via `receive` role while LOCKED!
    let good_proof = mint.mint_proof(64, p2pk_secret(our_pk1, None), true);
    let good_tok = Token::new(mint.url.clone(), vec![good_proof.clone()], None, CurrencyUnit::Sat).to_string();
    let acc = srv
        .handle_line(&json!({
            "id": 10, "role": "receive", "cmd": "accept",
            "args": { "payload": good_tok }
        }).to_string())
        .await;
    assert_eq!(acc["ok"], true, "valid locked coin must be accepted: {acc}");
    assert_eq!(acc["result"]["accepted"], 64);
    assert_eq!(acc["result"]["fee"], 1);
    assert_eq!(acc["result"]["keep"], 63);
    assert_eq!(acc["result"]["inbox_count"], 1);

    // `receive` role CANNOT call any other command
    let bad_role = srv
        .handle_line(&json!({ "id": 11, "role": "receive", "cmd": "status", "args": {} }).to_string())
        .await;
    assert_eq!(bad_role["ok"], false);

    // 2. REPLAY of exact same coin -> REFUSED
    let rep = srv
        .handle_line(&json!({
            "id": 12, "role": "receive", "cmd": "accept",
            "args": { "payload": good_tok }
        }).to_string())
        .await;
    assert_eq!(rep["ok"], false);
    assert!(rep["error"].as_str().unwrap().contains("already received"));

    // 3. DUPLICATE coin within same batch -> REFUSED
    let p_dup = mint.mint_proof(32, p2pk_secret(our_pk2, None), true);
    let dup_tok = Token::new(mint.url.clone(), vec![p_dup.clone(), p_dup], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, dup_tok.as_bytes()).is_err());

    // 4. WRONG MINT -> REFUSED
    let other_mint = SyntheticMint::new("https://other.mint.test", true, true);
    let p_other = other_mint.mint_proof(64, p2pk_secret(our_pk1, None), true);
    let other_tok = Token::new(other_mint.url.clone(), vec![p_other], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, other_tok.as_bytes()).is_err());

    // 5. MINT WITHOUT NUT-11 SUPPORT -> REFUSED
    let bad_mint = SyntheticMint::new("https://nonut11.mint.test", false, true);
    let mut pub_no11 = srv.test_public().clone();
    pub_no11.mints.insert(bad_mint.cached.url.clone(), bad_mint.cached.clone());
    let p_no11 = bad_mint.mint_proof(64, p2pk_secret(our_pk1, None), true);
    let tok_no11 = Token::new(bad_mint.url.clone(), vec![p_no11], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(&pub_no11, None, tok_no11.as_bytes()).is_err());

    // 6. MISSING DLEQ -> REFUSED
    let p_nodleq = mint.mint_proof(32, p2pk_secret(our_pk1, None), false);
    let tok_nodleq = Token::new(mint.url.clone(), vec![p_nodleq], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_nodleq.as_bytes()).is_err());

    // 7. FORGED DLEQ -> REFUSED
    let mut p_forged = mint.mint_proof(32, p2pk_secret(our_pk1, None), true);
    if let Some(ref mut d) = p_forged.dleq {
        d.e = SecretKey::generate();
    }
    let tok_forged = Token::new(mint.url.clone(), vec![p_forged], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_forged.as_bytes()).is_err());

    // 8. UNLOCKED COIN (plain secret) -> REFUSED
    let p_plain = mint.mint_proof(32, Secret::generate(), true);
    let tok_plain = Token::new(mint.url.clone(), vec![p_plain], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_plain.as_bytes()).is_err());

    // 9. LOCKED TO SOMEONE ELSE'S KEY -> REFUSED
    let stranger = SecretKey::generate().public_key();
    let p_stranger = mint.mint_proof(32, p2pk_secret(stranger, None), true);
    let tok_stranger = Token::new(mint.url.clone(), vec![p_stranger], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_stranger.as_bytes()).is_err());

    // 10. LOCKTIME PRESENT (clawback!) -> REFUSED
    let cond_lt = Conditions::new(Some(1_900_000_000), None, None, None, None, None).unwrap();
    let p_lt = mint.mint_proof(32, p2pk_secret(our_pk1, Some(cond_lt)), true);
    let tok_lt = Token::new(mint.url.clone(), vec![p_lt], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_lt.as_bytes()).is_err());

    // 11. REFUND KEY PRESENT (with locktime, per NUT-11) -> REFUSED
    let cond_ref = Conditions::new(Some(1_900_000_000), None, Some(vec![stranger]), None, None, None).unwrap();
    let p_ref = mint.mint_proof(32, p2pk_secret(our_pk1, Some(cond_ref)), true);
    let tok_ref = Token::new(mint.url.clone(), vec![p_ref], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_ref.as_bytes()).is_err());

    // 12. EXTRA PUBKEY / MULTISIG -> REFUSED
    let cond_multi = Conditions::new(None, Some(vec![stranger]), None, Some(2), None, None).unwrap();
    let p_multi = mint.mint_proof(32, p2pk_secret(our_pk1, Some(cond_multi)), true);
    let tok_multi = Token::new(mint.url.clone(), vec![p_multi], None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, tok_multi.as_bytes()).is_err());

    // 13. OVERSIZED PAYLOAD (> 64 KB) & TOO MANY COINS (> 64) -> REFUSED
    let huge = vec![b'A'; MAX_RECEIVE_BYTES + 1];
    assert!(check_locked_offline(srv.test_public(), None, &huge).is_err());

    let mut many = Vec::new();
    for _ in 0..=MAX_RECEIVE_COINS {
        many.push(mint.mint_proof(1, p2pk_secret(our_pk1, None), true));
    }
    let many_tok = Token::new(mint.url.clone(), many, None, CurrencyUnit::Sat).to_string();
    assert!(check_locked_offline(srv.test_public(), None, many_tok.as_bytes()).is_err());

    let _ = std::fs::remove_dir_all(&data);
    let _ = std::fs::remove_dir_all(&work);
}

#[test]
fn fuzz_receive_payload_never_panics() {
    let mut pub_state = PublicState::default();
    let mint = SyntheticMint::new("https://fuzz.mint.test", true, true);
    pub_state.mints.insert(mint.cached.url.clone(), mint.cached);

    // Deterministic xorshift64 PRNG over 500 malformed inputs
    let mut state: u64 = 0x5EED_CAFE_BABE_1234;
    let mut next_u8 = || -> u8 {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        (state & 0xff) as u8
    };

    let templates: &[&[u8]] = &[
        b"",
        b"   ",
        b"{}",
        b"{\"mint\":\"https://fuzz.mint.test\",\"proofs\":[]}",
        b"{\"mint\":\"not-a-url\",\"proofs\":[{}]}",
        b"cashuB",
        b"cashuAeyJ0b2tlbiI6W119",
        b"cashu:cashuB\xff\xfe",
        b"\x00\x01\x02\x03",
    ];
    for t in templates {
        assert!(check_locked_offline(&pub_state, None, t).is_err());
    }
    for i in 0..500usize {
        let len = (i * 37) % 1024;
        let mut buf = Vec::with_capacity(len + 16);
        match i % 4 {
            0 => buf.extend_from_slice(b"{"),
            1 => buf.extend_from_slice(b"cashuB"),
            2 => buf.extend_from_slice(b"cashu:cashuA"),
            _ => {}
        }
        for _ in 0..len {
            buf.push(next_u8());
        }
        assert!(check_locked_offline(&pub_state, None, &buf).is_err());
    }
}

#[test]
fn mock_vault_respects_roles_and_lock() {
    let mut mv = MockVault::new(false);
    let st = mv.handle_line(r#"{"id":1,"role":"app","cmd":"status"}"#);
    assert_eq!(st["result"]["locked"], true);
    assert_eq!(mv.handle_line(r#"{"id":2,"role":"app","cmd":"summary"}"#)["ok"], false);
    assert_eq!(mv.handle_line(r#"{"id":3,"role":"app","cmd":"unlock"}"#)["ok"], false);
    assert_eq!(mv.handle_line(r#"{"id":4,"role":"trusted","cmd":"unlock"}"#)["ok"], true);
    let sum = mv.handle_line(r#"{"id":5,"role":"app","cmd":"summary"}"#);
    assert_eq!(sum["ok"], true);
    assert!(sum["result"]["balance"].as_u64().unwrap() > 0);
    assert_eq!(mv.handle_line(r#"{"id":6,"role":"app","cmd":"pay_amount_confirm","args":{"amount":100}}"#)["ok"], false);
    assert_eq!(mv.handle_line(r#"{"id":7,"role":"trusted","cmd":"pay_amount_confirm","args":{"amount":100}}"#)["ok"], true);

    // Schema parity checks: invoice key, takeback "back", seeds_check, mint_info, settle, receive_online, seeds_list/addresses
    let q = mv.handle_line(r#"{"id":8,"role":"app","cmd":"mint_quote_create","args":{"mint":"https://testnut.cashu.space","amount":50000}}"#);
    assert_eq!(q["ok"], true);
    assert!(q["result"]["invoice"].as_str().unwrap().starts_with("lntb"));
    assert_eq!(q["result"]["advisory_over_cap"], true);

    let tb = mv.handle_line(r#"{"id":9,"role":"app","cmd":"takeback","args":{"mint":"https://testnut.cashu.space","id":"mock-tx-out-1"}}"#);
    assert_eq!(tb["ok"], true);
    assert_eq!(tb["result"]["back"], 210);

    let sc = mv.handle_line(r#"{"id":10,"role":"app","cmd":"seeds_check","args":{"words":["abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","about"]}}"#);
    assert_eq!(sc["ok"], true);
    assert_eq!(sc["result"]["valid"], true);

    let mi = mv.handle_line(r#"{"id":11,"role":"app","cmd":"mint_info","args":{"mint":"https://testnut.cashu.space"}}"#);
    assert_eq!(mi["ok"], true);
    assert_eq!(mi["result"]["fee_ppk"], 100);

    let st_res = mv.handle_line(r#"{"id":12,"role":"app","cmd":"settle","args":{"mint":"https://testnut.cashu.space"}}"#);
    assert_eq!(st_res["ok"], true);
    assert!(st_res["result"]["out"].as_u64().is_some());

    let ro = mv.handle_line(r#"{"id":13,"role":"app","cmd":"receive_online","args":{"mint":"https://testnut.cashu.space","token":"cashuBmock"}}"#);
    assert_eq!(ro["ok"], true);
    assert!(ro["result"]["received"].as_u64().unwrap() > 0);

    let sl = mv.handle_line(r#"{"id":14,"role":"app","cmd":"seeds_list"}"#);
    assert_eq!(sl["ok"], true);
    assert!(sl["result"]["items"][0]["followed"]["balance"].as_u64().is_some());
    assert!(sl["result"]["items"][0]["followed"]["next_index"].as_u64().is_some());

    let sa = mv.handle_line(r#"{"id":15,"role":"app","cmd":"seeds_addresses","args":{"id":"s-73c5da0a-test","chain":0,"from":0,"count":2}}"#);
    assert_eq!(sa["ok"], true);
    assert_eq!(sa["result"]["addresses"][0]["i"], 0);
    assert_eq!(sa["result"]["addresses"][0]["chain"], 0);
    assert_eq!(sa["result"]["addresses"][0]["path"], "m/84'/1'/0'/0/0");

    let fin = mv.handle_line(r#"{"id":16,"role":"trusted","cmd":"seeds_generate_ephemeral","args":{"mode":"finals","words":["abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon","abandon"]}}"#);
    assert_eq!(fin["ok"], true);
    assert_eq!(fin["result"]["finals"].as_array().unwrap().len(), 128);
}

#[tokio::test]
async fn persistent_receive_lock_unlock_and_claimed_replay_rejection() {
    enable_fast_kdf();
    let data = temp_dir("persist-rx-data");
    let work = temp_dir("persist-rx-work");
    let mut srv = VaultServer::new(data.clone(), work.clone()).unwrap();

    // Init unlocked vault and add synthetic mint
    let r = srv
        .handle_line(&json!({
            "id": 1, "role": "trusted", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], true);
    let mint = SyntheticMint::new("https://persist.mint.test", true, true);
    srv.test_insert_cached_mint(mint.cached.clone());

    // Request a payment address while unlocked
    let req = srv
        .handle_line(&json!({
            "id": 2, "role": "app", "cmd": "request",
            "args": { "mint": "https://persist.mint.test", "amount": 64, "url": "http://10.42.0.1/pay" }
        }).to_string())
        .await;
    assert_eq!(req["ok"], true);
    let pk = PublicKey::from_str(req["result"]["pubkey"].as_str().unwrap()).unwrap();

    let sc = SpendingConditions::new_p2pk(pk, None);
    let sec: Secret = sc.try_into().unwrap();
    let proof = mint.mint_proof(64, sec, true);
    let tok = Token::new(mint.url.clone(), vec![proof], None, CurrencyUnit::Sat).to_string();

    // Receive via `receive` role on the SAME persistent VaultServer
    let acc = srv
        .handle_line(&json!({
            "id": 3, "role": "receive", "cmd": "accept",
            "args": { "payload": tok }
        }).to_string())
        .await;
    assert_eq!(acc["ok"], true, "accept must succeed: {acc}");

    // Immediately visible in status and summary (zero split-brain)
    let st = srv
        .handle_line(&json!({ "id": 4, "role": "app", "cmd": "status", "args": {} }).to_string())
        .await;
    assert_eq!(st["result"]["inbox_count"], 1);
    assert_eq!(st["result"]["inbox_sats"], 64);

    let sum = srv
        .handle_line(&json!({ "id": 5, "role": "app", "cmd": "summary", "args": {} }).to_string())
        .await;
    assert_eq!(sum["ok"], true);
    assert_eq!(sum["result"]["inbox"], 64);
    assert_eq!(sum["result"]["inbox_count"], 1);

    // Lock + unlock preserves inbox and does NOT overwrite public.json with stale state
    assert_eq!(
        srv.handle_line(&json!({ "id": 6, "role": "app", "cmd": "lock", "args": {} }).to_string())
            .await["ok"],
        true
    );
    assert_eq!(
        srv.handle_line(&json!({
            "id": 7, "role": "trusted", "cmd": "unlock",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
            .await["ok"],
        true
    );
    let st2 = srv
        .handle_line(&json!({ "id": 8, "role": "app", "cmd": "status", "args": {} }).to_string())
        .await;
    assert_eq!(st2["result"]["inbox_count"], 1);
    assert_eq!(st2["result"]["inbox_sats"], 64);

    // Simulate claim removing the inbox entry while recording its claimed secret hashes
    let claimed_secrets: Vec<String> = srv.test_public().inbox[0].secrets.clone();
    srv.test_public_mut().inbox.clear();
    for s in &claimed_secrets {
        srv.test_public_mut().record_claimed_secret(s);
    }

    // Lock the vault: unlocked_held_secrets is now None AND inbox is empty,
    // yet replaying the already-claimed token MUST fail offline!
    srv.lock_now().unwrap();
    assert!(!srv.is_unlocked());
    let rep = srv
        .handle_line(&json!({
            "id": 9, "role": "receive", "cmd": "accept",
            "args": { "payload": tok }
        }).to_string())
        .await;
    assert_eq!(rep["ok"], false, "replay of claimed token must fail while locked");
    assert!(rep["error"].as_str().unwrap().contains("already received"));

    // Reloading PublicState from disk preserves claimed_secret_hashes too
    let reloaded = PublicState::load(&data.join("public.json"));
    assert!(check_locked_offline(&reloaded, None, tok.as_bytes()).is_err());

    let _ = std::fs::remove_dir_all(&data);
    let _ = std::fs::remove_dir_all(&work);
}

#[tokio::test]
async fn active_idle_timeout_locks_and_wipes_redb() {
    enable_fast_kdf();
    std::env::set_var("CS_VAULT_IDLE_SECS", "1");
    let data = temp_dir("idle-data");
    let work = temp_dir("idle-work");
    let mut srv = VaultServer::new(data.clone(), work.clone()).unwrap();
    std::env::remove_var("CS_VAULT_IDLE_SECS");

    let r = srv
        .handle_line(&json!({
            "id": 1, "role": "trusted", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], true);
    assert!(srv.is_unlocked());
    assert!(work.join("wallet.redb").exists());
    let wait = srv.time_until_idle_lock().expect("idle deadline must be armed");
    tokio::time::sleep(wait + std::time::Duration::from_millis(50)).await;
    assert!(srv.check_idle_lock(), "idle lock must trigger after timeout");
    assert!(!srv.is_unlocked());
    assert!(!work.join("wallet.redb").exists(), "wallet.redb must be wiped on idle lock");

    let _ = std::fs::remove_dir_all(&data);
    let _ = std::fs::remove_dir_all(&work);
}

#[test]
fn seeds_unified_schema_and_testnet_follow_cache() {
    let w: Vec<String> = ["abandon"; 11]
        .iter()
        .chain(["about"].iter())
        .map(|s| s.to_string())
        .collect();
    let mut secrets = crate::state::SecretState::new(w.join(" "));
    let saved = seeds::save_testnet_seed(&mut secrets, "Practice", "test", &w).unwrap();
    let sid = saved["id"].as_str().unwrap().to_string();

    // Testnet seed can persist FollowCache on StoredSeed
    secrets.testnet_seeds[0].last_follow = Some(crate::state::FollowCache {
        at: 1765065600,
        balance: 50_000,
        pending: 0,
        used: vec![],
        next: "tb1qexample".to_string(),
        next_index: 2,
        explorer: "https://mempool.space/testnet4/api".to_string(),
    });
    let list = seeds::list_items(&secrets);
    let f = &list["items"][0]["followed"];
    assert_eq!(f["balance"], 50_000);
    assert_eq!(f["next_index"], 2);
    assert_eq!(f["used_count"], 0);

    // derive_addresses includes chain, i, path, address
    let addrs = seeds::derive_addresses(&secrets, &sid, 0, 2, 2).unwrap();
    assert_eq!(addrs["addresses"][0]["chain"], 0);
    assert_eq!(addrs["addresses"][0]["i"], 2);
    assert_eq!(addrs["addresses"][0]["path"], "m/84'/1'/0'/0/2");
    assert!(addrs["addresses"][0]["address"].as_str().unwrap().starts_with("tb1q"));
}

#[tokio::test]
async fn seeds_follow_background_esplora_and_429_retry() {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    enable_fast_kdf();

    let data = temp_dir("follow-data");
    let work = temp_dir("follow-work");
    let mut srv = VaultServer::new(data.clone(), work.clone()).unwrap();

    let r = srv
        .handle_line(&json!({
            "id": 1, "role": "trusted", "cmd": "init",
            "args": { "passphrase_words": test_pass_words() }
        }).to_string())
        .await;
    assert_eq!(r["ok"], true);

    let w: Vec<String> = ["abandon"; 11]
        .iter()
        .chain(["about"].iter())
        .map(|s| s.to_string())
        .collect();
    let saved = srv
        .handle_line(&json!({
            "id": 2, "role": "trusted", "cmd": "seeds_save_testnet",
            "args": { "label": "Practice", "net": "test", "words": w }
        }).to_string())
        .await;
    assert_eq!(saved["ok"], true);
    let sid = saved["result"]["id"].as_str().unwrap().to_string();

    let addrs = srv
        .handle_line(&json!({
            "id": 3, "role": "app", "cmd": "seeds_addresses",
            "args": { "id": sid, "chain": 0, "from": 0, "count": 2 }
        }).to_string())
        .await;
    let addr0 = addrs["result"]["addresses"][0]["address"].as_str().unwrap().to_string();
    let addr1 = addrs["result"]["addresses"][1]["address"].as_str().unwrap().to_string();

    // Local mock Esplora HTTP server: returns HTTP 429 once on addr0, then 200 funded on addr0, empty on others
    let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
    let port = listener.local_addr().unwrap().port();
    let addr0_srv = addr0.clone();
    let hits_429 = std::sync::Arc::new(std::sync::atomic::AtomicUsize::new(0));
    let hits_429_bg = std::sync::Arc::clone(&hits_429);
    let srv_task = tokio::spawn(async move {
        loop {
            let Ok((mut sock, _)) = listener.accept().await else { break };
            let mut buf = [0u8; 2048];
            let n = sock.read(&mut buf).await.unwrap_or(0);
            let req = String::from_utf8_lossy(&buf[..n]);
            let first = req.lines().next().unwrap_or("");
            let path = first.split_whitespace().nth(1).unwrap_or("");
            let is_addr0 = path.ends_with(&addr0_srv);
            let resp = if is_addr0 && hits_429_bg.fetch_add(1, std::sync::atomic::Ordering::SeqCst) == 0 {
                "HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".to_string()
            } else if is_addr0 {
                let body = r#"{"chain_stats":{"funded_txo_sum":80000,"spent_txo_sum":5000,"tx_count":2},"mempool_stats":{"funded_txo_sum":5000,"spent_txo_sum":0,"tx_count":1}}"#;
                format!("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len())
            } else {
                let body = r#"{"chain_stats":{"funded_txo_sum":0,"spent_txo_sum":0,"tx_count":0},"mempool_stats":{"funded_txo_sum":0,"spent_txo_sum":0,"tx_count":0}}"#;
                format!("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len())
            };
            let _ = sock.write_all(resp.as_bytes()).await;
        }
    });

    std::env::set_var("CS_ESPLORA_TEST", format!("http://127.0.0.1:{port}"));
    std::env::set_var("CS_ESPLORA_PACE_MS", "0");

    // Start background follow
    let st = srv
        .handle_line(&json!({
            "id": 4, "role": "app", "cmd": "seeds_follow_start",
            "args": { "id": sid }
        }).to_string())
        .await;
    assert_eq!(st["ok"], true);
    assert_eq!(st["result"]["started"], true);

    // IPC remains responsive while follow runs
    let stat = srv
        .handle_line(&json!({ "id": 5, "role": "app", "cmd": "status", "args": {} }).to_string())
        .await;
    assert_eq!(stat["ok"], true);

    // Poll until done
    let mut final_res = None;
    for _ in 0..200 {
        let p = srv
            .handle_line(&json!({
                "id": 6, "role": "app", "cmd": "seeds_follow_poll",
                "args": { "id": sid }
            }).to_string())
            .await;
        assert_eq!(p["ok"], true);
        if p["result"]["done"] == true {
            final_res = Some(p["result"]["result"].clone());
            break;
        }
        tokio::time::sleep(std::time::Duration::from_millis(15)).await;
    }
    std::env::remove_var("CS_ESPLORA_TEST");
    std::env::remove_var("CS_ESPLORA_PACE_MS");
    srv_task.abort();

    let res = final_res.expect("background follow should complete");
    assert!(hits_429.load(std::sync::atomic::Ordering::SeqCst) >= 2, "must retry after 429");
    assert_eq!(res["balance"], 75000);
    assert_eq!(res["pending"], 5000);
    assert_eq!(res["used_count"], 1);
    assert_eq!(res["next"], addr1);
    assert_eq!(res["next_index"], 1);

    // Offline cached `seeds_followed` returns the persisted result
    let cached = srv
        .handle_line(&json!({
            "id": 7, "role": "app", "cmd": "seeds_followed",
            "args": { "id": sid }
        }).to_string())
        .await;
    assert_eq!(cached["ok"], true);
    assert_eq!(cached["result"]["balance"], 75000);
    assert_eq!(cached["result"]["next"], addr1);

    // remove_mint_confirm MUST refuse while public.inbox holds coins on that mint
    let murl = "https://testnut.cashu.space";
    srv.test_insert_cached_mint(crate::state::CachedMint {
        url: murl.to_string(),
        name: Some("Testnut".to_string()),
        description: None,
        motd: None,
        version: None,
        fee_ppk: 0,
        nut07: true,
        nut09: true,
        nut11: true,
        nut12: true,
        keysets: vec![],
        keys: std::collections::BTreeMap::new(),
    });
    srv.test_public_mut().inbox.push(crate::state::InboxEntry {
        timestamp: 0,
        mint_url: murl.to_string(),
        amount: 500,
        fee: 0,
        keep: 500,
        coins: vec![500],
        token: "cashuBtest".to_string(),
        pubkey_index: 0,
        secrets: vec![],
    });
    let rm_blocked = srv
        .handle_line(&json!({
            "id": 8, "role": "trusted", "cmd": "remove_mint_confirm",
            "args": { "url": murl }
        }).to_string())
        .await;
    assert_eq!(rm_blocked["ok"], false);
    assert!(rm_blocked["error"].as_str().unwrap_or("").contains("inbox"));

    let _ = std::fs::remove_dir_all(&data);
    let _ = std::fs::remove_dir_all(&work);
}
