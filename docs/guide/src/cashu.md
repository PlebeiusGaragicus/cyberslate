# Cashu

A hardware-isolated Cashu eCash purse, offline Wi-Fi receiver, mint manager, and Bitcoin seed toolkit. Hidden by default
until you switch it on in **Apps › Settings › Hidden apps**.

**Pocket money only:** Start with a test mint (`https://testnut.cashu.space`) and pocket-money amounts only. Never store
mainnet Bitcoin seed words on the CyberSlate: mainnet seeds can be generated and viewed once on a trusted screen, and
are never saved.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Locked view

When the vault is locked (at launch, on tap of **Lock**, when the Kindle sleeps, or after 5 minutes idle), your balance
and history stay hidden. Only the count and total of unclaimed incoming coins are shown.

From the locked screen you can:

- **Unlock** — opens the trusted BIP-39 word keyboard (screenshots are blocked and pressed keys leave no tap highlight).
- **Receive Offline (Wi-Fi)** — accepts P2PK-locked ecash from a phone directly into the inbox without unlocking the vault.
- **Seed Tools (Ephemeral)** — generates a 12- or 24-word seed from hardware RNG, dice rolls, or coin flips without unlocking.

> app cashu ROSSINI_VAULT_MOCK=1 ROSSINI_VAULT_MOCK_LOCKED=1 KAPPS_PREVIEW=1
> wait 2
> shot locked

## Home screen

Once unlocked, the home screen shows your balance on the selected mint, any pending outgoing coins, an **Advisory cap**
reminder when your balance exceeds your chosen pocket-money limit (default 50,000 sat; warns without blocking), and any
unclaimed coins waiting in your inbox.

- **Receive** and **Send** open the main payment flows.
- **Coins**, **Mints**, and **Seeds** open your denomination stacks, mint list, and Bitcoin seed/watch-only accounts.
- **Lock** in the header immediately zeroizes unlocked state and re-seals the vault; **…** opens Vault Settings.

> app cashu ROSSINI_VAULT_MOCK=1 KAPPS_PREVIEW=1
> wait 2
> shot home

## Sending ecash

Tap **Send** to enter an amount in sats. Cashu checks whether you already have exact coins for an offline payment or
need change from the mint over Wi-Fi. Tap **Pick coins** in the header (or **Coins** on Home) to build a manual pile of
denominations.

Tapping **Pay** opens a trusted confirmation card over a blurred backdrop. Confirming **Pay** mints/encodes the bearer
token inside the vault and displays a scannable **Send QR** with **S / M / L** size buttons and **Invert**. Screenshots
are refused on both the confirmation card and the Send QR screen, and leaving flashes the panel through black.

> tap 557 384
> wait 0.6
> tap 142 372
> tap 379 660
> tap 379 660
> shot send
> tap 379 959
> wait 0.8
> shot pay-confirm
> tap 536 579
> wait 0.9
> shot send-qr
> tap 44 44
> wait 0.6

## Coins

**Coins** lists your unspent denominations (`4,096 ×1`, `2,048 ×2`, …). Tap denominations to assemble an exact pile and
tap **Send pile**, or use **Tidy** (claim inbox + settle outgoing + restock small coins) and **Restock small** when on Wi-Fi.

> tap 142 465
> wait 0.7
> shot coins
> tap 44 44
> wait 0.6

## Receiving ecash

Tap **Receive** to switch between:

- **Offline (Wi-Fi)** — works even while the vault is locked. The Kindle starts its own local Wi-Fi network and serves a
  payment page (`http://10.42.0.1/`) running as `nobody`. Step 1 shows the **Join Wi-Fi** QR; step 2 shows the **Pay Page**
  QR. Incoming tokens are checked offline for mint signature, DLEQ proof, and P2PK lock to your one-time public key before
  being accepted into the inbox.
- **Lightning** — requires the vault to be unlocked. Creates a BOLT11 mint quote QR and mints blind ecash coins once paid.

> tap 200 384
> wait 0.7
> tap 379 959
> wait 0.8
> shot receive-wifi
> tap 550 182
> wait 0.6
> shot receive-pay
> tap 379 959
> wait 0.5
> tap 44 44
> wait 0.6

## Mints and Nostr discovery

**Mints** lists your configured mints with their balance, fee (ppk), and NUT-07/09/11/12 capabilities.

- Tap **+** to add a mint by HTTPS URL (verified through a trusted confirmation card; mints must support NUT-07, NUT-09,
  NUT-11, and NUT-12).
- Tap **Discover** to browse mints announced on Nostr via NIP-87 (kinds `38172` and `38000`).
- Tap any mint to view its MOTD, **Tidy coins**, **Restock small**, or remove it (confirmed via popup card).

> tap 379 465
> wait 0.7
> shot mints
> tap 44 44
> wait 0.6

## Seeds and watch-only accounts

**Seeds** holds saved **testnet** Bitcoin seeds and **watch-only xpubs** (`xpub`/`zpub`/`tpub`/`vpub` on any network).

- Tap **+** to open the trusted **Generate Bitcoin Seed** screen (hardware RNG, SeedSigner-compatible 50/99 dice rolls,
  or 128/256 coin flips). Testnet seeds can be saved into the encrypted vault; mainnet seeds are displayed once and never
  written to disk.
- Tap **Watch** to add a watch-only extended public key.
- Tap an account to scan its next receive address QR, **Follow** its balance via mempool.space, export its **zpub / xpub /
  Descriptor** QR, or browse derived receive and change addresses.

> tap 615 465
> wait 0.7
> shot seeds
> tap 379 150
> wait 0.7
> shot seed-detail
> tap 44 44
> wait 0.5
> tap 44 44
> wait 0.5

## Vault settings and security

Tap **…** in the Cashu header to adjust your **Advisory pocket-money cap**, verify your **Wallet Seed Backup** (enables
auto-wipe after 10 wrong passphrases), **Change Passphrase**, **Restore Coins From Mints (NUT-13)**, **Lock Vault Now**,
or **Wipe** the encrypted vault.

### What Cashu does by itself and its limits

- **Isolation:** Cryptographic keys, Argon2id passphrase derivation, and blind signing run in `rossini-vault` inside its
  own mount namespace with no access to `/mnt/us`. The unlocked wallet database lives in RAM `/tmp` and is re-encrypted
  into `/var/local/cashu/vault.enc` and zero-wiped on lock or sleep.
- **Auto-lock:** Locks automatically when the Kindle sleeps, when Cashu exits, or after 5 minutes idle.
- **No screenshots on secrets:** Every passphrase, seed word, payment confirmation, and bearer Send QR screen refuses
  screenshots and clears the panel on exit.
- **Custodial mint risk:** Cashu ecash is only as safe as the mint you choose. Keep balances at pocket-money levels and
  verify your 12-word NUT-13 backup before loading meaningful funds.
