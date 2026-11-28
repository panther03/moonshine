# Working on Moonshine

Start with [the subsystem map](doc/architecture.md), then the relevant header.
`AGENTS.md` contains additional porting and hardware constraints. Older PR notes
are investigation history; current source and shared headers define the contract.

## Get a build working

1. Install Git LFS and obtain the repository's toolchain/LFS assets.
2. Run `python setup_venv.py`. Use that virtualenv's Python for all scripts below.
3. Run `python scripts/developer_check.py`. It reports missing build dependencies
   without modifying the checkout or downloading anything.
4. Build all three regions for Wii and standard Dolphin.

```text
python scripts/release_prerelease.py build --prototype 80
```

The release command configures `build/pr80-console` and `build/pr80-emu` with
the same public Timewarp flags. It enables MSGT and leaves private diagnostics
off. Use `--cmake /path/to/cmake` if needed, `--jobs N` to choose parallelism,
or `--target console` or `--target emu` to build one platform.

Build receipts record source hashes, the feature profile, and protected timer
checks. A source change invalidates the receipts. Rebuild before packaging.

For Wii and Dolphin ZIPs in English and Japanese, supply clean regional disc
dumps. Dolphin packaging applies the patches to temporary copies, verifies the
changed and unchanged bytes, then removes the copies. Only source-free patches
go into ZIPs. No disc dumps are needed for compile and host test checks.

```text
python scripts/release_prerelease.py package --prototype 80 --jp-iso JP.iso --us-iso US.iso --pal-iso PAL.iso
```

For Wii ZIPs only, use `package --prototype 80 --target console`. Output is
create-only in `build/pr80-package-release`, or a path set with `--output`.
The manifest records the verification performed. Verify controller play, timing,
and online behavior separately before publishing.

## Make a change

* Find the owning subsystem below before editing `main.cpp` or `menu.cpp`.
  Keep game effects in the feature owner and presentation in the menu.
* State the invariant in a short header comment: who owns the data, when it is
  valid, and what invalidates it. Explain hardware footguns, not obvious syntax.
* Keep numeric setting/bind IDs append-only. Check actual capacity first; a
  spare enum number does not imply spare persistent storage.
* Use the shared wire/file headers on both sides of a mailbox. Validate external
  lengths, versions, required features and checksums before publishing data.
* Do not expand a memory reservation to solve a link failure. Read
  `include/susamune/mem2_map.h` and the pinned-link receipt. New cold functions
  require explicit ownership in `scripts/pinned_cold_extensions.py`.
* Never update the protected timer baseline just to make a build pass. Any
  intended timing change needs a separate decision and regional evidence.
* For game struct offsets, consult the SMS decomp and all three regional maps.
  An address or struct layout that works on JP does not establish PAL safety.

## Test the affected contract

Run from the repository root with `scripts` on `PYTHONPATH`. On Windows:

```powershell
$env:PYTHONPATH = Join-Path (Get-Location) 'scripts'
python -m unittest scripts.test_live_race_match scripts.test_live_group scripts.test_online_menu_routes
```

Run the same host parity gate used before merges with:

```text
python scripts/run_parity.py --host-only --output build/parity
```

After building both platforms, also validate each regional manifest and packed
mod with the parity runner.

```text
python scripts/run_parity.py --wii-build build/pr80-console --dolphin-build build/pr80-emu --output build/parity-paired
```

The cross-builds and host checks cover the release profile. A gameplay run is
still required for hardware timing and presentation.
The subsystem map names focused suites. Several native fixtures use the bundled
Windows host compiler and load generated DLLs; they are not portable Linux tests.
Use a writable TEMP directory. Socket tests need real loopback access. Do not
describe a skipped compiler/socket test as passing.

Evidence has three distinct levels:

| Evidence | Establishes | Does not establish |
|---|---|---|
| Host regression | Protocol, formats, ownership, state transitions | Wii timing or GPU behavior |
| Patched Dolphin runtime | Boot, real rendering, hooked game paths | Wii network smoothness or capture-card behavior |
| Wii test | Actual hardware behavior for the tested setup | Untested regions/player counts |

For a release, retain the build/source receipts, ZIP readback, Dolphin export
checks and SD readback. Use the verified ZIP for installation, preserve unrelated
SD files, and back up replaced files. See `AGENTS.md` for the required SD layout.

## Report a bug so someone else can reproduce it

Include prototype number, JP/US/PAL, Wii or Dolphin version, stage/episode and
practice profile, exact steps, relevant settings/binds, expected/actual behavior,
and any crash log. For online add player count, host device, which side has the
problem, same-network versus internet, and the connection diagnostics. Include
the build receipt when available. Report a rare issue as unconfirmed until it
has been reproduced; preserve the last known working package.
