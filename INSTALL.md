# Installing CyberSlate on a Kobo Libra Colour

There are no prebuilt binaries and no installer: you build from source and a coding agent walks you through it. The
details behind each step are in `docs/kobo-libra-colour.md`; what runs on the device and the ways back to stock Kobo
are in `docs/own-stack.md`. For a Kindle, use branch `kindle`.

## You need

- A **Kobo Libra Colour** (`monza`, N428 / N428B) on 4.x firmware. No jailbreak: its built-in SSH is enough.
- A Mac or Linux machine with `zig` (0.13+), `cc`, `python3` (3.11+), `git`, `curl`, `ssh`.

## Steps

1. **Check the build on your machine.**
   `tools/build.sh --host .build/cyberslate && tools/check.sh --quick`: zero warnings, no failed screens.
2. **Turn on the Kobo's SSH.** Over USB, rename `.kobo/ssh-disabled` to `.kobo/ssh-enabled` (and set
   `SideloadedMode=true` to skip the Kobo account), then reboot (`docs/kobo-libra-colour.md`, section 3).
3. **Give it your key.** `tools/init-ssh.sh` makes `ssh/cyberslate_ed25519`; put the `.pub` in the Kobo's
   `/.ssh/authorized_keys` and its address in `ssh/kobo_host`. Check with `tools/kssh uname -a`. The first deploy
   writes the slate's name there in the address's place (`cyberslate-XXXX.local`, the last four of its serial
   number; `kobo-startup.sh name`): the name holds on every network, the address does not.
4. **Build for the device.** `tools/build.sh .build/cyberslate-kobo`, `tools/build-python.sh` (CPython for
   `/opt/python3`) and `tools/build-kobo-kmod.sh` (the headset microphone's `monza_sco.ko`): the commands are in
   `docs/kobo-libra-colour.md`, section 4.
5. **Install, then turn on CyberSlate at boot.** The first install stages the build into `/opt/cyberslate`; after
   that, `tools/deploy.sh` sends only what changed. `device/kobo-startup.sh on` adds the boot hook (`off` takes it
   away).

## The way back

Stock Kobo is never deleted, only held back. **Settings › Kobo** starts it; a boot that CyberSlate didn't finish
falls back to it on the next boot; creating `/mnt/onboard/KOBO` over USB forces it; the recovery partition is
untouched.
