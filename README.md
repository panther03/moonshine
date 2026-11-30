# Moonshine 3.0.0 Timewarp

Moonshine is a Super Mario Sunshine practice mod for Wii through Nintendont and for standard Dolphin. Timewarp adds full-world ghost replays, in-game sharing through Delfino Ghosts and live races with up to four players. It supports **JP 1.0, US and PAL** and includes practice tools based on the [GCT generator](https://gct.zint.ch/).

[Downloads](https://github.com/panther03/moonshine/releases/tag/V3.0.0) · [English guidebook](https://dogecyanide.github.io/moonshine-site/?lang=en#guide) · [日本語ガイド](https://dogecyanide.github.io/moonshine-site/?lang=ja#guide) · [Release notes](doc/release-notes-v3.0.0.md)

<p align="center">
  <a href="doc/showcase.webp">
    <img src="doc/showcase.webp" alt="Moonshine menus and practice features">
  </a>
</p>

## Features

- **Practice** with three RAM savestate slots, persistent state archives, configurable button binds, frame advance, adjustable slowdown, noclip, collision and load-zone viewers, and RNG controls.
- **Build TAS projects** with input recordings and checkpoints, or use Free Camera keyframes to create camera paths with adjustable timing and easing.
- **Record and share MSGT ghosts.** Recording starts automatically on level entry and keeps subareas together. Watch the full replay in the same game region, compare two ghosts with Watch 2, or race a saved run. Browse, download and publish eligible ghosts through Delfino Ghosts.
- **Play online** in private rooms for two to four players with Wii and Dolphin crossplay. Free roam, race individual levels, run Stageloader playlists or play draft sets.
- **Track runs** with individual-level PB profiles, Any% Plaza segments, Stageloader and streak practice, live splits, optional per-Shine playlist deltas, finish breakdowns, records and achievements.
- **Customise the Guidebook menu and HUD.** Search settings, mark Shined favourites and save named layouts. Adjust timer precision, movement readouts, input displays, Mario and FLUDD colours, and menu trim and text.

> [!WARNING]
> Disable external Gecko practice codes when using Moonshine. Moonshine already includes many of these features, and external patches can interfere with them. For example, the Gecko Level Select code can break Instant Restart.

## Installation

| Platform | English menus | Japanese menus |
| --- | --- | --- |
| Wii | [English Launcher](https://github.com/panther03/moonshine/releases/download/V3.0.0/Moonshine_ENGLISH-MENUS_Launcher_V3.0.0_US-PAL-JP.zip) | [日本語ランチャー](https://github.com/panther03/moonshine/releases/download/V3.0.0/Moonshine_JAPANESE-MENUS_Launcher_V3.0.0_US-PAL-JP.zip) |
| Dolphin | [English BPS patches](https://github.com/panther03/moonshine/releases/download/V3.0.0/Moonshine_ENGLISH-MENUS_Dolphin_V3.0.0_US-PAL-JP.zip) | [日本語版（JP 1.0）](https://github.com/panther03/moonshine/releases/download/V3.0.0/Moonshine_JAPANESE-MENUS_Dolphin_V3.0.0_JP.zip) |

### Wii

1. Copy the ZIP's `apps` folder to the root of your SD card. The app goes in `/apps/moonshine_launcher`.
2. Open Moonshine from the Homebrew Channel and select your region. Choose your own ISO/CISO on SD or USB, or select **Disc Drive** for a physical disc.
3. Launch Sunshine and press **Y + Start**, the default shortcut for the Moonshine menu.

Both Wii downloads support JP 1.0, US and PAL. The Japanese package uses Japanese launcher menus and Japanese in-game Moonshine menus with JP Sunshine. Its US and PAL in-game Moonshine menus are in English.

When updating, replace the app files and keep your `/Moonshine data` folder. If your old app is still in `apps/susamune_launcher`, rename it to `apps/moonshine_launcher` before copying the update. Use the build that made your older states and TAS projects to open them, and make fresh ones in 3.0.0.

Moonshine data lives on the device the launcher starts from. It includes per-region settings and binds in `moonshine.ini`, records, ghosts, states, TAS projects and crash reports. Put a custom `background.png` or `bgm.mp3` in `Moonshine data/theme/`. [Data folder guide](https://dogecyanide.github.io/moonshine-site/#guide/data)

### Dolphin

1. Extract the ZIP and install Python 3.10 or later. On Windows, drag your own clean Sunshine ISO onto `Apply-ISO.cmd`. On other systems, run `python3 apply_patch.py "path/to/Sunshine.iso"`. The patcher checks the source and writes a separate Moonshine ISO.
2. In Dolphin, choose **File → Open User Folder**, then close Dolphin completely. On Windows, drag the user folder onto `Setup-Dolphin.cmd`. On other systems, run `python3 setup_dolphin_data.py --help` for setup options.
3. Open the patched ISO and use **Y + Start** to open the Moonshine menu. To restore goop correctly with savestates, set **Graphics → Hacks → Texture Cache Accuracy** to **Safe**.

The setup script configures 32 MiB MEM1, disables MMU, sets Serial Port 1 to **Broadband Adapter (HLE)** for online play and Delfino Ghosts, and uses a dedicated **Slot B GCI Folder** for Moonshine's persistent data. Keep your normal Sunshine save in Slot A. To exchange `.msgt` files, close Dolphin and use the bundled `manage_data.py`.

| Game region | Clean ISO CRC32 | Clean ISO MD5 |
| --- | --- | --- |
| JP 1.0 (`GMSJ01`) | `C3B17583` | `3B07A4BB22DB926B177E207F9D7F0D87` |
| US (`GMSE01`) | `771AD977` | `0C6D2EDAE9FDF40DFC410FF1623E4119` |
| PAL (`GMSP01`) | `4C1D3641` | `72C4860D8555D5E790628E348ABC244D` |

[Full Dolphin setup guide](https://dogecyanide.github.io/moonshine-site/#guide/dolphin)

## Development

Moonshine uses AI-assisted development. See the [contributor guide](CONTRIBUTING.md) and [subsystem map](doc/architecture.md) for build and project details.

## Credits

- https://gct.zint.ch/ and all its authors - Psychonauter, Noki Doki, sup39, Milk. 
    - Disassembled gecko codes were used to implement the practice features ported from these codes. 
    - Also used the assembly source at https://forgejo.sup39.dev/sms/supSMS-GeckoCode by sup39 as reference.
- https://github.com/DotKuribo/BetterSunshineEngine/
    - Used heavily as reference. Clang fork with CodeWarrior ABI support used to compile mod (toolchain/)
- https://github.com/DotKuribo/SunshineHeaderInterface
    - THANK YOU FOR WRITING THIS
- https://github.com/SuperrSonic/Better-Nintendont
    - Nintendont fork used as base for the launcher in this repo
- https://github.com/doldecomp/sms
    - fed to the LLMs to know how everything works

## FAQ

### How do the savestates work?

Moonshine uses spare memory to snapshot game state. A state restores in the matching area and episode, including checkpoints made during many cutscenes or animations.

### Does it support GameCube hardware?

The supported platforms are Wii through Nintendont and Dolphin.

[More questions and troubleshooting](https://dogecyanide.github.io/moonshine-site/#faq)
