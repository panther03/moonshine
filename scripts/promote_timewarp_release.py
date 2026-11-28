"""Promote the verified Timewarp candidate without changing any game payloads."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from package_launcher import APP_NAME
from release_prerelease import REGIONS, Release, ROOT, sources, write_archive

VERSION = "3.0.0 Timewarp"
TAG = "V3.0.0"
PACKAGING_SOURCES = {
    "README.md", "doc/guide-en.md", "doc/guide-ja.md", "doc/release-notes-v3.0.0.md",
    "scripts/promote_timewarp_release.py", "scripts/test_release_branding.py",
}
PR_BRANDING = re.compile(r"\bPR[0-9]{1,4}\b|Timewarp Prototype|プロトタイプ".encode("utf-8"), re.I)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def verify_files(path, receipt):
    if digest(path.read_bytes()) != receipt["sha256"]:
        raise ValueError(f"Candidate archive hash differs: {path.name}")
    with zipfile.ZipFile(path) as archive:
        members = archive.namelist()
        if len(set(members)) != len(members) or set(members) != set(receipt["files"]):
            raise ValueError(f"Candidate inventory differs: {path.name}")
        files = {name: archive.read(name) for name in members}
    for name, data in files.items():
        if receipt["files"][name] != {"bytes": len(data), "sha256": digest(data)}:
            raise ValueError(f"Candidate file hash differs: {name}")
    return files


def launcher(files, release, language, builds):
    prefix = release.app + "/"
    if any(not name.startswith(prefix) for name in files):
        raise ValueError("Unexpected file outside the candidate app")
    files = {name.removeprefix(prefix): data for name, data in files.items()}
    if files["language.txt"] != (language + "\n").encode("ascii"):
        raise ValueError("Candidate launcher language differs")
    for region in REGIONS:
        if digest(files[f"mod_{region}.bin"]) != builds[region]["sha256"]:
            raise ValueError(f"Wii {region} module differs from the verified build")
    meta = ET.fromstring(files["meta.xml"])
    if meta.findtext("version") != release.version:
        raise ValueError("Unexpected candidate launcher version")
    meta.find("name").text = "Moonshine Launcher" if language == "en" else "Moonshine 日本語ランチャー"
    meta.find("version").text = VERSION
    meta.find("short_description").text = VERSION
    meta.find("long_description").text = meta.findtext("long_description").replace(release.version, VERSION)
    files["meta.xml"] = ET.tostring(meta, encoding="utf-8", xml_declaration=True)
    for name in ("guide-en.md", "guide-ja.md"):
        files[name] = (ROOT / "doc" / name).read_bytes()
    return {f"{APP_NAME}/{name}": data for name, data in files.items()}


def dolphin(files, release, language):
    regions = REGIONS if language == "en" else ("jp",)
    if {name for name in files if name.startswith("patches/")} != {f"patches/moonshine_{r}.bps" for r in regions}:
        raise ValueError("Unexpected Dolphin patch regions")
    for region in regions:
        sha = digest(files[f"patches/moonshine_{region}.bps"])
        proof = json.loads(files[f"verification/{region}.json"])
        if (proof["export"]["ui_language"] != language or not proof["export"]["passed"] or
                proof["export"]["patch_sha256"] != sha or proof["application"]["patch_sha256"] != sha or
                not proof["application"]["dol_matches_plan"] or not proof["application"]["assets_unchanged"]):
            raise ValueError(f"Dolphin patch proof differs for {language}/{region}")
    old = release.version.encode("ascii")
    if files["README.txt"].count(old) != 1:
        raise ValueError("Unexpected candidate Dolphin title")
    files["README.txt"] = files["README.txt"].replace(old, VERSION.encode("ascii"))
    return files


def promote(candidate, output, release):
    if output.exists():
        raise FileExistsError(f"Output already exists: {output}")
    manifest = json.loads((candidate / "release-manifest.json").read_text(encoding="utf-8"))
    if not manifest["passed"] or manifest["version"] != release.version:
        raise ValueError("Promotion requires a verified candidate release")
    old, current = manifest["sources"], sources()
    changed = {name for name in old.keys() | current.keys() if old.get(name) != current.get(name)}
    if changed - PACKAGING_SOURCES:
        raise ValueError(f"Candidate has non-packaging source changes: {sorted(changed - PACKAGING_SOURCES)}")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".timewarp-final-", dir=output.parent) as temporary:
        staging = Path(temporary) / "release"
        staging.mkdir()
        assets = []
        for target, platform in (("console", "Launcher"), ("emu", "Dolphin")):
            for language, label in (("en", "ENGLISH"), ("ja", "JAPANESE")):
                receipt = manifest["archives"][target][language]
                files = verify_files(candidate / receipt["path"], receipt)
                if target == "console":
                    files = launcher(files, release, language, manifest["builds"]["console"])
                else:
                    files = dolphin(files, release, language)
                if any(PR_BRANDING.search(name.encode("utf-8")) or PR_BRANDING.search(data)
                       for name, data in files.items() if not name.endswith((".bps", ".bin", ".dol", ".png"))):
                    raise ValueError("Candidate branding remains")
                regions = "JP" if target == "emu" and language == "ja" else "US-PAL-JP"
                name = f"Moonshine_{label}-MENUS_{platform}_{TAG}_{regions}.zip"
                result = write_archive(staging, name, files)
                assets.append({"name": name, "sha256": result["sha256"], "bytes": (staging / name).stat().st_size})
        (staging / "release-manifest.json").write_text(json.dumps(
            {"version": VERSION, "tag": TAG, "assets": assets}, indent=2) + "\n", encoding="utf-8")
        (staging / "SHA256SUMS.txt").write_text(
            "".join(f"{asset['sha256']}  {asset['name']}\n" for asset in assets), encoding="ascii")
        staging.rename(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--prototype", required=True, type=int)
    args = parser.parse_args()
    promote(args.candidate.resolve(), args.output.resolve(), Release(args.prototype))
    print(args.output.resolve())
