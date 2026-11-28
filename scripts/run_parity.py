"""Run the Moonshine Wii/Dolphin parity regression matrix on a development PC."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
REGIONS = ("jp", "us", "pal")

# Each module runs in its own process. Some fixtures load a Windows DLL whose
# filename is also used by another fixture.
MATRIX = {
    "Launcher and regions": (
        "test_launcher_startup", "test_launcher_input", "test_launcher_japanese", "test_power_button", "test_launcher_power_fast",
        "test_launcher_revision_warning", "test_launcher_iso_cache", "test_mod_boot_cache", "test_japanese_ui",
        "test_dolphin_patch_apply", "test_package_timewarp_dolphin", "test_release_prerelease", "test_timewarp_mod_v4", "test_mod_transport",
        "test_ghost_model_vault", "test_shadow_asset_checksums",
        "test_persistence_write_safety", "test_data_migration_fatfs",
    ),
    "Menu, controls and practice": (
        "test_menu_button_edges", "test_menu_search", "test_menu_search_enumeration",
        "test_menu_search_bind", "test_settings_preview_save", "test_layout_profiles", "test_layout_profile_kernel", "test_layout_profile_card",
        "test_native_hud_precision", "test_native_timer_draw", "test_native_timer_transform", "test_qft_tas_badge",
        "test_iling_attempt_lifecycle", "test_iling_secret_restart", "test_il_splits", "test_secret_intro",
        "test_paused_warp_departure", "test_slowdown_bind", "test_metadata_values",
        "test_metadata_layout", "test_shined_settings", "test_practice_menu_routes",
        "test_practice_visuals", "test_collision_world", "test_movement_display",
        "test_noclip_camera",
        "test_stage_playlists", "test_stageloader_shine_delta", "test_stage_delta_hud", "test_stage_playlist_wii", "test_stage_playlist_dolphin", "test_wheel_playlist_results",
        "test_iling_episode_persistence", "test_iling_episode_routes", "test_il_plaza_picker", "test_v233_streak_states", "test_menu_sounds",
        "test_practice_speed", "test_practice_director_phase", "test_practice_input_gate", "test_practice_dialogue_hold", "test_fast_text_message",
        "test_movement_timing_display", "test_camera_path", "test_replay_policy", "test_practice_replay_settings", "test_replay_camera_graphics", "test_camera_hook_chain",
        "test_pachinko_spin", "test_king_boo_entry", "test_finish_breakdown",
        "test_finish_breakdown_persistence", "test_menu_native_icon",
    ),
    "Savestates and TAS": (
        "test_state_codec", "test_state_store", "test_savestate_explicit_slots", "test_savestate_shared_ram",
        "test_savestate_queue", "test_savestate_held_binds", "test_savestate_regions", "test_movie_shortcuts",
        "test_savestate_archive", "test_state_storage_client", "test_ghost_state_archive", "test_tas_archive_scenes", "test_tas_project", "test_practice_checkpoints",
        "test_ghost_savestate_prefix",
        "test_dolphin_archive", "test_setup_dolphin_data", "test_dolphin_records_persistence",
        "test_mario_color_persistence",
    ),
    "Online sessions and rendering": (
        "test_online_menu_routes", "test_live_race_wire", "test_live_race_session", "test_live_race_match",
        "test_live_race_lifecycle", "test_live_race_join", "test_live_group",
        "test_live_group_rules", "test_live_draft", "test_live_p2p", "test_live_ghost", "test_live_stun",
        "test_moonshine_net_worker",
        "test_live_colours", "test_dolphin_network", "test_dolphin_live_transport",
    ),
    "Ghost capture and replay": (
        "test_ghost_recording_manager", "test_ghost_recording_native", "test_ghost_attempt",
        "test_ghost_trace_prepare_client", "test_ghost_trace_producer", "test_ghost_departure",
        "test_ghost_trace_fast_producer", "test_ghost_trace_async",
        "test_ghost_trace_retirement", "test_ghost_trace_retirement_fatfs",
        "test_ghost_trace_automatic_producer", "test_ghost_trace_warm_producer",
        "test_dolphin_trace_writer",
        "test_ghost_trace_logical", "test_ghost_trace_stream", "test_ghost_trace_index",
        "test_ghost_trace_race_projection", "test_wii_ghost_race", "test_dolphin_ghost_race",
        "test_ghost_visual_provider", "test_ghost_world_replay", "test_ghost_world_input",
        "test_ghost_actor_report", "test_ghost_trace_actor_cache", "test_replay_held_render", "test_ghost_world_takeover",
        "test_ghost_watch_two", "test_ghost_tas_clock", "test_ghost_menu_paging",
    ),
    "Ghost sharing and account": (
        "test_ghost_trace_export", "test_ghost_trace_share", "test_ghost_trace_storage",
        "test_ghost_trace_publication", "test_ghost_trace_read_storage",
        "test_ghost_service", "test_ghost_service_native", "test_ghost_msgt_download", "test_ghost_simulation", "test_ghost_account",
        "test_ghost_storage_paging", "test_ghost_transfer_lease", "test_dolphin_ghost_library",
        "test_dolphin_files", "test_dolphin_trace_archive", "test_dolphin_msgt_sharing", "test_dolphin_data_files",
        "test_dolphin_https", "test_dolphin_http",
        "test_dolphin_web", "test_dolphin_account",
    ),
}

REQUIRED_OPTIONS = {
    "ENABLE_COMPRESSED_MOD": "ON", "TIMEWARP_PINNED_LINK": "ON",
    "TIMEWARP_SHARED_STORE": "ON", "TIMEWARP_LIVE_RACING": "ON",
    "TIMEWARP_QF_MEMORY": "ON", "TIMEWARP_UPPER_MENU_CODE": "ON",
    "MOONSHINE_GHOST_TRACE": "ON", "MOONSHINE_MEMORY_TELEMETRY": "OFF",
    "MOONSHINE_MEMORY_CAPTURE": "OFF", "MOONSHINE_GHOST_TRACE_CONTROL": "OFF",
}


def run_module(task, output, work, launcher):
    group, name = task
    work = work / name
    work.mkdir()
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", PYTHONUTF8="1",
               MOONSHINE_TEST_WORK=str(work))
    if launcher is not None:
        env["MOONSHINE_LAUNCHER_BUILD"] = str(launcher)
    try:
        completed = subprocess.run(
            [sys.executable, "-B", "-m", "unittest", name],
            cwd=ROOT / "scripts", env=env, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=240,
        )
        log = completed.stdout + completed.stderr
        status = completed.returncode
    except subprocess.TimeoutExpired as ex:
        log = (ex.stdout or b"").decode("utf-8", "replace") + (ex.stderr or b"").decode("utf-8", "replace")
        log += "\nModule exceeded 240 seconds.\n"
        status = 124
    (output / f"{name}.log").write_text(log, encoding="utf-8")
    total = re.search(r"^Ran (\d+) tests? in ", log, re.MULTILINE)
    skips = re.search(r"^(?:OK|FAILED) \([^\n]*skipped=(\d+)", log, re.MULTILINE)
    tests = int(total[1]) if total else 0
    skipped = int(skips[1]) if skips else 0
    return {"group": group, "module": name, "status": status, "tests": tests,
            "skipped": skipped, "passed": status == 0 and tests > skipped,
            "log": f"{name}.log"}


def verify_profile(build, emulator):
    from gen_mod_bin import build_mod_bin, verified_artifact
    from mod_transport import GAMES
    from timewarp_emulator_export import verify_current_inputs

    cache = dict(re.findall(r"^([\w]+):[^=\n]+=([^\r\n]*)$",
                            (build / "CMakeCache.txt").read_text(encoding="utf-8"), re.MULTILINE))
    role = "emu" if emulator else "console"
    flags = dict(REQUIRED_OPTIONS, IS_EMULATOR="ON" if emulator else "OFF")
    wrong = {name: cache.get(name) for name, value in flags.items() if cache.get(name) != value}
    if wrong or set(cache.get("VERS", "").split(";")) != set(REGIONS):
        raise ValueError(f"{role} does not have the public three-region configuration: {wrong}")

    proofs = {}
    for region in REGIONS:
        manifest = json.loads((build / f"susamune_manifest_{region}.json").read_bytes())
        if manifest["target"] != role or manifest["game_id"] != GAMES[region]:
            raise ValueError(f"{role}/{region}: wrong platform or game ID in the manifest")
        receipt = json.loads(verified_artifact(manifest["pinned_link_receipt"], build, "pinned link receipt"))
        if receipt["target"] != role or receipt["region"] != region or receipt["passed"] is not True:
            raise ValueError(f"{role}/{region}: wrong or failed linker receipt")
        verify_current_inputs(receipt, build, region)
        data = (build / f"mod_{region}.bin").read_bytes()
        if build_mod_bin(manifest, format_version=4, base_dir=build) != data:
            raise ValueError(f"{role}/{region}: generated binary differs from the checked manifest")
        proofs[region] = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    return proofs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/parity")
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=2)
    parser.add_argument("--host-only", action="store_true", help="run source and native host regressions")
    parser.add_argument("--wii-build", type=Path, help="verify regional artifacts in a public Wii build")
    parser.add_argument("--dolphin-build", type=Path, help="verify regional artifacts in a public Dolphin build")
    parser.add_argument("--group", action="append", choices=tuple(MATRIX), help="run only this host group (repeatable)")
    args = parser.parse_args()
    paired = args.wii_build is not None and args.dolphin_build is not None
    if (args.host_only and (args.wii_build or args.dolphin_build)) or (not args.host_only and not paired):
        parser.error("choose --host-only, or supply both build directories")
    args.output.mkdir(parents=True, exist_ok=True)
    modules = [(group, module) for group, names in MATRIX.items() if not args.group or group in args.group
               for module in names]
    report = {"scope": "host and build artifacts" if paired else "host tests", "groups": args.group,
              "modules": [], "builds": {}, "gameplay_tested": False}
    if paired:
        for option, label, emulator in ((args.wii_build, "Wii", False), (args.dolphin_build, "Dolphin", True)):
            try:
                report["builds"][label] = {"passed": True, "regions": verify_profile(option.resolve(), emulator)}
            except (OSError, ValueError, TypeError, KeyError) as error:
                report["builds"][label] = {"passed": False, "error": str(error)}
                print(f"FAIL {label} artifacts: {error}", flush=True)
    launcher = args.wii_build.resolve() / "launcher" if args.wii_build else None
    with tempfile.TemporaryDirectory(prefix="ms-parity-") as scratch:
        with ThreadPoolExecutor(max_workers=args.jobs) as workers:
            futures = [workers.submit(run_module, task, args.output, Path(scratch), launcher) for task in modules]
            for future in futures:
                result = future.result()
                report["modules"].append(result)
                status = "PASS" if result["passed"] else "FAIL"
                print(f"{status} {result['module']} ({result['tests']} tests, {result['skipped']} skipped)", flush=True)
    report["passed"] = all(result["passed"] for result in report["modules"] + list(report["builds"].values()))
    report["test_count"] = sum(result["tests"] for result in report["modules"])
    receipt = args.output / "report.json"
    receipt.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"{report['test_count']} tests. Report: {receipt.resolve()}", flush=True)
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
