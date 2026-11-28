# Wii and Dolphin parity checks

Use a clean supported JP 1.0, US, or PAL copy. Build both public profiles from
one source revision. For standard Dolphin, use the settings supplied with its
package and a separate test user directory. Use test save data on both targets.
Record the build, game region, UI language, controller and Dolphin version
alongside each result.

Run the automated host suite from the repository root with the project's Python
environment. It writes individual module logs and a machine-readable report.

```text
python scripts/run_parity.py --host-only --output build/parity
```

To check the paired artifact sets as well, build `mod_bins` in the public Wii
and Dolphin profiles, then run:

```text
python scripts/run_parity.py --wii-build build/public/console --dolphin-build build/public/emu --output build/parity
```

Use the actual build directory names if they differ. This checks all three region
manifests, link evidence, module bytes and build flag settings. It does not play
through a level. Run the following cases with actual builds before claiming
runtime parity. Mark each outcome Pass, Fail, Blocked, or Untested. An unavailable
feature is Blocked when the intended release promises it.

| ID | Run on | Steps and expected result |
| :--- | :--- | :--- |
| BOOT-1 | Wii and Dolphin, JP/US/PAL | Boot normally twice with separate test data. Load a file each time and enter the Plaza. Confirm the build and region match. |
| BOOT-2 | Wii, JP 1.1 | Select JP 1.1. The launcher explains the unsupported revision and returns to selection. |
| BOOT-3 | Wii, SD/USB or disc | Select a supported disc and alternate game storage. Verify settings stay on the launcher device across reboot. |
| INPUT-1 | Wii native GameCube and Dolphin USB adapter | Tap and alternate D-pad directions at a fast rate. Each press moves the selection once. Hold one direction and check repeat. |
| INPUT-2 | Both, EN and JP | Tap and hold B, L and R across menus. Verify one action per press unless the control is intended to repeat. |
| UI-1 | Both, JP | Type in EN and JP where offered, use backspace and leave the keyboard. Search terms with and without results. Open a returned option. |
| UI-2 | Both | Change theme, metadata and timer colours. Leave and reopen menus, reboot, and verify the saved layout. |
| PRACTICE-1 | Both | Use the warp wheel, menu IL, save screen and regular pause. Check transitions and reset a Sirena 4 run across its subareas. |
| PRACTICE-2 | Both, JP | Try the Pachinko spin and King Boo laugh skip in ordinary play. Repeat after a state load. |
| PRACTICE-3 | Both, PAL | Try the King Boo laugh skip from Sirena 5 Full and reset on the hotel/Beach route. |
| STATE-1 | Both | Fill all three RAM slots with different scenes. Overwrite one, load each in turn and confirm the right scene and position. |
| STATE-2 | Both | Export a state saved during automatic ghost capture. Load it back after reboot. Position, settings that belong to the state and practice context restore. For Wii, the original RAM slot keeps ghost continuation during the same session. |
| STATE-3 | Both | Try an archive from a different region/build. The rejection leaves the current game and existing RAM slots intact. |
| STATE-4 | Wii | Load from the usual bind immediately after reset while recording is busy. The state restores promptly and an interrupted recording stops cleanly. |
| TAS-1 | Both | Use frame advance, save a timed project with checkpoints, reopen after reboot and replay. Preserve assistance and suppress normal PBs. |
| GHOST-1 | Wii and Dolphin | Record a normal level entry and an IL. Save latest, reboot, reopen the library and watch each from a different level. |
| GHOST-2 | Wii and Dolphin | Record Sirena 4 through hotel, casino and secret. Save one take and watch the subarea transitions. |
| GHOST-3 | Wii | Store a take longer than ten minutes, verify the named duration and completion, and watch through the old ten-minute boundary. |
| GHOST-4 | Wii and Dolphin | Watch one clean and one TAS replay. Verify the replay and TAS labels, input display and freecam. Try a reset during replay. No replay updates PBs, splits, achievements or streaks. |
| GHOST-5 | Wii | Export a multi-stage MSGT and import it into a second installation of the same region. Watch the imported file. Confirm a wrong-region file refuses playback before a warp. |
| GHOST-6 | Wii | Make recording storage unavailable, restore it, and enter a new playable level. Automatic recording resumes without a Wii restart. |
| GHOST-7 | Wii and Dolphin | Select Race on an eligible personal MSGT, start its level twice, and confirm that the same ghost renders both times. Watch the same file through its full world. Race an eligible imported MSGT and check that it gives no competitive credit or split comparison. |
| GHOST-8 | Wii and Dolphin | Inspect the export prompt. MSGT offers file export where available. Check that upload is offered for service-supported files and that a downloaded compatible entry plays. |
| GHOST-9 | Wii and Dolphin | Use X Watch 2 on a saved personal MSGT and select a second recording from the same route. Confirm both models render, R cycles shared splits, Z switches to elapsed time, holding D-pad Left rewinds, and B + Start stops. Then start ordinary Watch on one file. |
| NET-1 | Wii→Dolphin and Dolphin→Wii | Host once on each device on separate networks. Check costumes, movement, water and name tags in both directions and after a level change. |
| NET-2 | Wii and Dolphin | After the only guest leaves before racing, change race mode while the host is alone. Rejoin and verify the new setup on both ends. |
| NET-3 | Wii and Dolphin | Reconnect after a brief outage and after rejoining with a fresh guest session. Confirm visuals resume and the room keeps its current round. |
| NET-4 | Mixed platforms, 3p/4p | Finish a draft and a stage playlist. Test ready, forfeit, host end and the next race. Repeat with four independently visible players. |
| NET-5 | Mixed regions and platforms | Stay connected for 15 minutes and change areas several times. Check for drift, late positions, reconnect prompts and stale room state. |

The host suites cover the codecs, file journals, storage ownership, simulated
connections and menu inputs. Keep Dolphin runtime and Wii hardware results
alongside the automated report.

Dolphin uses its ordinary 32 MiB MEM1 override and per-region Slot B GCI
Folder. Keep Slot A empty when testing Watch. Verify Ghosts → Save latest,
close Dolphin after the success message, restart against the same card folder,
and use Watch from a different stage. Check that the related achievement and
ghost count also survive the restart. `scripts/timewarp_dolphin_msgt_runtime.py`
automates this PAL flow with an isolated profile and a temporary clean-disc copy.

The Dolphin trace arena has 7.625 MiB total for pending takes and a loaded
replay. The virtual card also limits saved bytes and file count. Exercise
capacity refusal and a successful retry after freeing space. Bridge saved
MSGT files with the packaged `manage_data.py` while Dolphin is closed.
Race latest still uses the resident race track. Watch 2 compares both visual tracks in one stage.
Continuing a recording from a RAM savestate has its own acceptance case.
