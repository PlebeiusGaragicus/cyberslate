# About

Which build of the CyberSlate is installed, and on what Kindle. The screen to read from when you report a problem.

*Every screenshot here is drawn on a Mac by the CyberSlate's own code, on invented data (`tools/guide.py`).*

## Getting here

> app apps
> tap 292 852
> wait 1
> press 292 852 where

Apps › Utilities › **About**.

## The screen

> tap 292 852
> wait 1
> shot about

There is nothing to set here: **‹** goes back. The values in this picture are samples.

**CYBERSLATE** at the top is in the lettering you chose for Apps, with the build under it.

THIS BUILD

- **Build**: the version of the code this build was made from, as a short code. It adds "with changes not committed"
  when the build held changes that no version has. A build that wasn't put there by the install script says "Not
  installed by deploy-rossini.sh".
- **Installed**: the day and time it was installed, by the clock of the computer that installed it.
- **Fingerprint**: the first eight characters of the program's checksum. Two Kindles with the same fingerprint run the
  same program.
- **Installs**: how many times a build has been installed on this Kindle, and since which day.
- **This run**: how long the app has been running since it last started.

THIS KINDLE

- **Model**: Kindle Basic 2024 or Kindle Oasis 3.
- **Software**: the version of Amazon's software.
- **Linux**: the version of the Kindle's kernel.
- **Up for**: how long since the Kindle last started up.
- **Storage**: the room free, and the size, of the Kindle's storage.

A value that can't be read shows as a dash.

## What it doesn't do

- It reads everything once, as it opens. Open it again for fresh numbers.
- It uses no network: it doesn't look for a newer build, and nothing is installed from here.
