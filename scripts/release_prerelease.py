"""Build and verify Moonshine Timewarp packages from the current checkout."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from gen_mod_bin import build_mod_bin, verified_artifact
from package_dolphin_native import FILES as DOLPHIN_FILES
from package_launcher import launcher_files
from package_timewarp_dolphin import verify_application
from timewarp_emulator_export import export as export_dolphin, verify_current_inputs
from timewarp_wii_online_probe import installer_checks, kernel_budget, STATE_SHARE_FILES
import timewarp_timer_guard as timer

ROOT = Path(__file__).resolve().parents[1]
REGIONS = ("jp", "us", "pal")
PUBLIC_OPTIONS = {
    "ENABLE_COMPRESSED_MOD": "ON",
    "TIMEWARP_PINNED_LINK": "ON",
    "TIMEWARP_SHARED_STORE": "ON",
    "TIMEWARP_HEAP_GAP": "ON",
    "TIMEWARP_QUICK_REPLAY": "ON",
    "TIMEWARP_LIVE_RACING": "ON",
    "TIMEWARP_QF_MEMORY": "ON",
    "TIMEWARP_UPPER_MENU_CODE": "ON",
    "MOONSHINE_GHOST_TRACE": "ON",
    "VERIFY_TIMEWARP_TIMER": "ON",
    "ENABLE_SAVESTATE_DBG": "OFF",
    "ENABLE_MEM_DIAGNOSTICS": "OFF",
    "ENABLE_DEBUG_WARPS": "OFF",
    "UPDATE_ISO_METADATA": "OFF",
    "LAUNCHER_DISABLE_SUSAMUNE_PATCH": "OFF",
    "MOONSHINE_MEMORY_TELEMETRY": "OFF",
    "MOONSHINE_MEMORY_CAPTURE": "OFF",
    "MOONSHINE_MEMORY_MONITOR_ONLY": "OFF",
    "MOONSHINE_GHOST_TRACE_CONTROL": "OFF",
    "SUSAMUNE_SAVE_PROBE": "OFF",
    "TIMEWARP_QF_MEMORY_PILOT": "OFF",
}


@dataclass(frozen=True)
class Release:
    number: int
    summary: str = "Development prerelease"

    def __post_init__(self):
        if self.number < 27 or self.number > 9999:
            raise ValueError("Use the archived packager for PR26 or earlier")

    @property
    def tag(self):
        return f"pr{self.number}"

    @property
    def version(self):
        return f"3.0.0 Timewarp PR{self.number}"

    @property
    def app(self):
        return f"apps/moonshine_online_prototype_{self.number}"

    def tree(self, target):
        if target not in ("console", "emu"):
            raise ValueError("Unknown build target")
        return ROOT / "build" / f"{self.tag}-{target}"


PROTECTION = dict(timer_symbols_identical=96, protected_string_atoms_identical=5,
                  dependency_anchors_identical=9, retail_hook_writes_identical=34)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def sources():
    names = subprocess.check_output([
        "git", "ls-files", "-co", "--exclude-standard", "src", "include", "scripts",
        "data", "doc", "launcher", "native", "tools/state_share", "tools/dolphin_online",
        "tools/ghost_trace/inspect_trace.py", "maps", "vendor", "cmake", "toolchain",
        "CMakeLists.txt", "CMakePresets.json", "README.md", "CONTRIBUTING.md", "LICENSE"],
        cwd=ROOT, text=True).splitlines()
    return {name: sha((ROOT / name).read_bytes()) for name in sorted(set(names))
            if not name.endswith("nintendont_devkitpro_win32.zip")}


def profile(release, target):
    if target not in ("console", "emu"):
        raise ValueError("Unknown build target")
    return dict(PUBLIC_OPTIONS, IS_EMULATOR="ON" if target == "emu" else "OFF",
                VERS=";".join(REGIONS), LAUNCHER_DEFAULT_SOURCE="sd",
                LAUNCHER_VERSION=release.version)


def configure(release, cmake, target):
    ninja = Path(sys.executable).with_name("ninja.exe" if sys.platform == "win32" else "ninja")
    if not ninja.is_file():
        ninja = shutil.which("ninja")
    if not ninja:
        raise ValueError("Run with the build virtualenv Python, or put Ninja on PATH")
    command = [cmake, "-S", str(ROOT), "-B", str(release.tree(target)), "-G", "Ninja",
               "-DCMAKE_MAKE_PROGRAM=" + str(ninja), "-DSUSAMUNE_PYTHON=" + sys.executable]
    command.extend(f"-D{name}={value}" for name, value in profile(release, target).items())
    subprocess.run(command, cwd=ROOT, check=True)


def verified_profile(release, target):
    expected = profile(release, target)
    keys = {}
    for line in (release.tree(target) / "CMakeCache.txt").read_text().splitlines():
        setting, separator, value = line.partition("=")
        if separator and ":" in setting:
            name, kind = setting.split(":", 1)
            if name in expected and kind != "INTERNAL":
                keys[name] = value
    differences = [name for name, value in expected.items() if keys.get(name) != value]
    if differences:
        raise ValueError("Release build options differ: " + ", ".join(differences))
    return expected


def checked_build(release, target):
    build = release.tree(target)
    verified_profile(release, target)
    baseline = json.loads(timer.BASELINE.read_text())
    timer.verify(baseline, build, target, REGIONS)
    result, mods = {}, {}
    for region in REGIONS:
        manifest_path = build / f"susamune_manifest_{region}.json"
        manifest = json.loads(manifest_path.read_text())
        if (manifest.get("target") != target or manifest.get("transport_environment") !=
                ("console" if target == "console" else "dolphin")):
            raise ValueError("Wrong target manifest: " + region)
        if not manifest.get("menu_code"):
            raise ValueError("Current MSGT menu image missing: " + region)
        proof_bytes = verified_artifact(manifest["pinned_link_receipt"], build, "link receipt")
        proof = json.loads(proof_bytes)
        verify_current_inputs(proof, build, region)
        if proof.get("passed") is not True or proof.get("protection") != PROTECTION:
            raise ValueError("Protected code checks failed: " + region)
        elf = build / f"susamune_{region}.o"
        if sha(elf.read_bytes()) != proof["elf_sha256"]:
            raise ValueError("Linked image differs: " + region)
        packed = build_mod_bin(manifest, format_version=4, base_dir=build)
        if packed != (build / f"mod_{region}.bin").read_bytes():
            raise ValueError("Packed mod differs: " + region)
        result[region] = dict(bytes=len(packed), sha256=sha(packed), protection=proof["protection"],
                              manifest_sha256=sha(manifest_path.read_bytes()),
                              link_receipt_sha256=sha(proof_bytes),
                              remaining_bytes=proof["capacity"]["remaining_bytes"])
        mods[region] = (packed, manifest)
    return result, mods


def build(release, cmake, target, jobs):
    configure(release, cmake, target)
    before = sources()
    targets = ["launcher"] if target == "console" else ["mod_bins", "japanese_ui"]
    command = [cmake, "--build", str(release.tree(target)), "--target", *targets, "--parallel", str(jobs)]
    log_path = release.tree(target) / f"{release.tag}-build.log"
    with log_path.open("w", encoding="utf-8") as log:
        completed = subprocess.run(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT)
    print(log_path.read_text(encoding="utf-8")[-8000:])
    completed.check_returncode()
    descriptions, _ = checked_build(release, target)
    if before != sources():
        raise ValueError("Sources changed during build; repeat after edits finish")
    save(release.tree(target) / f"{release.tag}-build-receipt.json", dict(
        passed=True, target=target, profile=verified_profile(release, target),
        command=command, sources=before, mods=descriptions,
        scope="Current source build and protected-region checks; no hardware runtime claim"))


def write_archive(output, filename, files):
    archive_path = output / filename
    with zipfile.ZipFile(archive_path, "x", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, (2026, 10, 24, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    with zipfile.ZipFile(archive_path) as archive:
        if (archive.testzip() is not None or sorted(archive.namelist()) != sorted(files) or
                any(archive.read(name) != data for name, data in files.items())):
            raise ValueError("Package readback differs")
    digest = sha(archive_path.read_bytes())
    archive_path.with_suffix(".zip.sha256").write_text(digest + "  " + filename + "\n", encoding="ascii")
    return dict(path=filename, sha256=digest, files={
        name: dict(bytes=len(data), sha256=sha(data)) for name, data in files.items()})


def build_dolphin_archives(release, output, isos):
    build = release.tree("emu")
    common = {name: (ROOT / path).read_bytes() for name, path in DOLPHIN_FILES.items()}
    readme = {
        "en": (
            f"Moonshine {release.version} - standard Dolphin\n\n"
            "Use Python 3.10 or later and a clean JP 1.0, US, or PAL ISO. "
            "On Windows, drag the ISO onto Apply-ISO.cmd. On other systems, run "
            "python apply_patch.py with the original ISO path.\n\n"
            "In Dolphin, choose File > Open User Folder, then close Dolphin. "
            "Drag its user folder onto Setup-Dolphin.cmd, or run "
            "python setup_dolphin_data.py --help. Open the patched ISO after setup. "
            "The default menu shortcut is Y + Start.\n\n"
            "Close Dolphin before sharing or importing files. Run python manage_data.py --help. "
            "Use export-ghost for a saved MSGT GCI and import-ghost for a same-region Wii export. "
            "Dolphin memory card capacity still applies.\n"
        ),
        "ja": (
            f"Moonshine {release.version} - Dolphin 日本語版\n\n"
            "Python 3.10 以降と、未改造の日本版 1.0 ISO を用意してください。"
            "Windows では ISO を Apply-ISO.cmd にドラッグします。"
            "その他の環境では python apply_patch.py に元の ISO のパスを指定します。\n\n"
            "Dolphin の「ファイル」からユーザーフォルダーを開き、Dolphin を終了します。"
            "フォルダーを Setup-Dolphin.cmd にドラッグするか、"
            "python setup_dolphin_data.py --help を実行してください。"
            "セットアップ後にパッチ済み ISO を起動します。"
            "初期設定では Y ＋ スタートでメニューが開きます。\n\n"
            "ファイルを共有・読み込みする前に Dolphin を終了してください。"
            "python manage_data.py --help を実行してください。"
            "保存した MSGT の GCI には export-ghost を使用します。"
            "同じ地域の Wii 版から書き出した MSGT には import-ghost を使用します。\n"
        ),
    }
    archives = {}
    with tempfile.TemporaryDirectory(prefix="dolphin-patch-", dir=output) as folder:
        folder = Path(folder)
        for language, label in (("en", "English"), ("ja", "Japanese")):
            files = dict(common)
            files["README.txt"] = readme[language].encode("utf-8")
            regions = REGIONS if language == "en" else ("jp",)
            for region in regions:
                patch = folder / f"moonshine_{region}.bps"
                proof = export_dolphin(isos[region], build, region, patch, language)
                application = verify_application(isos[region], build, patch, region, folder / "verification.iso")
                files["patches/" + patch.name] = patch.read_bytes()
                files[f"verification/{region}.json"] = (json.dumps(
                    dict(export=proof, application=application), indent=2) + "\n").encode("utf-8")
                patch.unlink()
                patch.with_suffix(".bps.json").unlink()
            filename = f"Moonshine-PR{release.number}-Dolphin-{label}.zip"
            archives[language] = write_archive(output, filename, files)
    return archives


def collect_packages(release, output, isos=None):
    current = sources()
    builds, mods = {}, None
    for target in (("console", "emu") if isos else ("console",)):
        receipt = json.loads((release.tree(target) / f"{release.tag}-build-receipt.json").read_text())
        if receipt.get("passed") is not True or receipt["sources"] != current:
            raise ValueError("Build source receipt is stale: " + target)
        if receipt.get("profile") != profile(release, target):
            raise ValueError("Build feature profile is stale: " + target)
        builds[target], checked = checked_build(release, target)
        if builds[target] != receipt["mods"]:
            raise ValueError("Build artifacts differ from source receipt: " + target)
        if target == "console":
            mods = checked
    launcher = release.tree("console") / "launcher"
    boot = launcher / "shared/boot.dol"
    kernel = launcher / "group-arm/kernel/kernel.bin"
    kernel_zip = launcher / "shared/data/kernel.zip"
    with zipfile.ZipFile(kernel_zip) as archive:
        if archive.namelist() != ["kernel.bin"] or archive.read("kernel.bin") != kernel.read_bytes():
            raise ValueError("Packed kernel differs")
    if kernel_zip.read_bytes() not in boot.read_bytes():
        raise ValueError("Launcher does not embed current kernel")
    budget = kernel_budget(launcher / "group-arm/kernel/kernel.elf")
    paths = [release.tree("console") / f"mod_{region}.bin" for region in REGIONS]
    files = launcher_files(boot, paths, source="sd", version=release.version, language="en",
                           japanese_ui=release.tree("console") / "ja_ui.bin")
    files = {name.replace("apps/moonshine_launcher", release.app, 1): data for name, data in files.items()}
    meta = ET.fromstring(files[release.app + "/meta.xml"])
    meta.find("name").text = f"Moonshine PR{release.number}"
    meta.find("short_description").text = release.summary
    files[release.app + "/meta.xml"] = ET.tostring(meta, encoding="utf-8", xml_declaration=True)
    for suffix, name in (("testing", "TESTING.txt"), ("next-steps", "NEXT-STEPS.txt")):
        notes = ROOT / f"doc/{release.tag}-{suffix}.txt"
        if notes.is_file():
            files[release.app + "/" + name] = notes.read_bytes()
    for name in STATE_SHARE_FILES:
        files[release.app + "/State sharing/" + name] = (ROOT / "tools/state_share" / name).read_bytes()
    for label, source in (("Moonshine", "LICENSE"), ("BearSSL", "launcher/third_party/bearssl/LICENSE.txt")):
        files[f"{release.app}/licenses/{label}.txt"] = (ROOT / source).read_bytes()
    installer = installer_checks(output, mods)
    for name in ("source", "dll"):
        installer[name]["path"] = Path(installer[name]["path"]).relative_to(output).as_posix()
    archives = {"console": {}}
    for language, label in (("en", "English"), ("ja", "Japanese")):
        variant = dict(files)
        variant[release.app + "/language.txt"] = (language + "\n").encode("ascii")
        filename = f"Moonshine-PR{release.number}-Wii-{label}.zip"
        archives["console"][language] = write_archive(output, filename, variant)
    if isos:
        archives["emu"] = build_dolphin_archives(release, output, isos)
    if sources() != current:
        raise ValueError("Sources changed during packaging")
    save(output / "release-manifest.json", dict(passed=True, version=release.version, archives=archives,
        builds=builds, kernel_budget=budget, installer=installer, sources=current,
        scope="Source builds, protected-region checks, installer and ZIP checks; configured Dolphin patches are also applied and compared. Runtime and hardware acceptance are separate."))


def package(release, output, isos=None):
    if output.exists():
        raise FileExistsError("Package directory is create-only: " + str(output))
    if isos and set(isos) != set(REGIONS):
        raise ValueError("Full packaging requires clean JP, US and PAL ISOs")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".moonshine-release-", dir=output.parent) as folder:
        staged = Path(folder) / "candidate"
        staged.mkdir()
        collect_packages(release, staged, isos)
        staged.rename(output)
    print(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prototype", type=int, required=True)
    parser.add_argument("--summary", default="Development prerelease")
    parser.add_argument("mode", choices=("configure", "build", "package"))
    parser.add_argument("--target", choices=("console", "emu", "all"), default="all")
    parser.add_argument("--cmake", default=shutil.which("cmake") or "cmake")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--output", type=Path, default=None)
    for region in REGIONS:
        parser.add_argument(f"--{region}-iso", type=Path, help=f"Clean {region.upper()} ISO for Dolphin patches")
    args = parser.parse_args()
    release = Release(args.prototype, args.summary)
    if args.mode == "package":
        if args.target == "emu":
            parser.error("Use --target all for four downloads, or --target console for Wii only")
        isos = {region: getattr(args, region + "_iso") for region in REGIONS}
        if args.target == "all" and not all(isos.values()):
            parser.error("Provide --jp-iso, --us-iso and --pal-iso, or choose --target console")
        output = args.output or ROOT / "build" / f"{release.tag}-package-release"
        package(release, output.resolve(), isos if args.target == "all" else None)
    else:
        for target in (("console", "emu") if args.target == "all" else (args.target,)):
            if args.mode == "configure":
                configure(release, args.cmake, target)
            else:
                build(release, args.cmake, target, args.jobs)


if __name__ == "__main__":
    main()
