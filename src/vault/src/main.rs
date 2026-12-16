//! cyberslate-vault — isolated Cashu ecash & Seeds vault daemon for CyberSlate.
//!
//! Usage:
//!   cyberslate-vault --dir /var/local/cashu [--work /tmp/vault]
//!   cyberslate-vault --mock [--locked]
//!   cyberslate-vault --bench-kdf

mod crypto;
mod harden;
mod mock;
mod protocol;
mod seeds;
mod state;
mod wallet;

#[cfg(test)]
mod tests;

use std::path::PathBuf;
use std::time::Instant;

use anyhow::Result;
use argon2::{Algorithm, Argon2, Params, Version};
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use zeroize::Zeroizing;

fn bench_kdf() -> Result<()> {
    let salt = b"cyberslate-kdf-bench";
    for (label, m_kib, t_cost) in [
        ("64 MiB  t=2", 65_536u32, 2u32),
        ("128 MiB t=2", 131_072u32, 2u32),
        ("128 MiB t=3", 131_072u32, 3u32),
        ("256 MiB t=2", 262_144u32, 2u32),
    ] {
        let params = Params::new(m_kib, t_cost, 1, Some(32))
            .map_err(|e| anyhow::anyhow!("params: {e}"))?;
        let a2 = Argon2::new(Algorithm::Argon2id, Version::V0x13, params);
        let mut out = Zeroizing::new([0u8; 32]);
        let t0 = Instant::now();
        a2.hash_password_into(b"abandon ability able about above absent", salt, out.as_mut())
            .map_err(|e| anyhow::anyhow!("argon2: {e}"))?;
        println!("argon2id {label}: {} ms", t0.elapsed().as_millis());
    }
    Ok(())
}

#[tokio::main(flavor = "current_thread")]
async fn main() -> Result<()> {
    harden::harden_process();

    let args: Vec<String> = std::env::args().collect();
    let mut data_dir = PathBuf::from("/var/local/cashu");
    let mut work_dir = PathBuf::from(format!("/tmp/cyberslate/vault-{}", std::process::id()));
    let mut mock_mode = false;
    let mut mock_locked = false;
    let mut bench = false;

    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--dir" => {
                i += 1;
                if i < args.len() {
                    data_dir = PathBuf::from(&args[i]);
                }
            }
            "--work" => {
                i += 1;
                if i < args.len() {
                    work_dir = PathBuf::from(&args[i]);
                }
            }
            "--mock" => mock_mode = true,
            "--locked" => mock_locked = true,
            "--bench-kdf" => bench = true,
            "-h" | "--help" => {
                eprintln!("usage: cyberslate-vault --dir PATH [--work PATH] | --mock [--locked] | --bench-kdf");
                return Ok(());
            }
            other => {
                eprintln!("cyberslate-vault: unknown flag '{other}'");
                std::process::exit(2);
            }
        }
        i += 1;
    }

    if bench {
        return bench_kdf();
    }

    let stdin = BufReader::new(tokio::io::stdin());
    let mut lines = stdin.lines();
    let mut stdout = tokio::io::stdout();

    if mock_mode {
        let mut mv = mock::MockVault::new(!mock_locked);
        while let Ok(Some(line)) = lines.next_line().await {
            let trimmed = line.trim();
            if trimmed.is_empty() {
                continue;
            }
            let resp = mv.handle_line(trimmed);
            let mut s = serde_json::to_string(&resp)?;
            s.push('\n');
            stdout.write_all(s.as_bytes()).await?;
            stdout.flush().await?;
        }
        return Ok(());
    }

    let mut srv = protocol::VaultServer::new(data_dir, work_dir)?;
    loop {
        let next_line = if let Some(wait) = srv.time_until_idle_lock() {
            tokio::select! {
                line = lines.next_line() => line,
                _ = tokio::time::sleep(wait) => {
                    srv.check_idle_lock();
                    continue;
                }
            }
        } else {
            lines.next_line().await
        };
        match next_line {
            Ok(Some(line)) => {
                let trimmed = line.trim();
                if trimmed.is_empty() {
                    continue;
                }
                let resp = srv.handle_line(trimmed).await;
                let mut s = serde_json::to_string(&resp)?;
                s.push('\n');
                stdout.write_all(s.as_bytes()).await?;
                stdout.flush().await?;
            }
            _ => break,
        }
    }
    srv.lock_now()?;
    Ok(())
}
