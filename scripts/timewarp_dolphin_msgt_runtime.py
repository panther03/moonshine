"""Verify the ordinary MSGT Save latest and Watch flow on standard PAL Dolphin.

Uses an owned process, temporary disc copy and private Slot B. Only the
controller adapter and calls to select the test level/read status are private.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import time
from unittest.mock import patch

from elftools.elf.elffile import ELFFile

from build_dolphin_https import checked_image
import dolphin_ghost_assets
from setup_dolphin_data import core_options, identity
from timewarp_cold_runtime import Dol, Runtime, branch
from timewarp_emulator_export import plan_dol, read_disc, unused_disc_span, verify_build
from timewarp_state_measure import ROOT

GAME = 0x474d5350
START, A, B, Y, R, D_UP = 0x1000, 0x0100, 0x0200, 0x0800, 0x0020, 0x0008
TARGET_STAGE, OTHER_STAGE = 0x0200, 0x0302
TRACE_MAGIC, MANIFEST_MAGIC = b"MSTR", b"MSGM"


def build_adapter(folder, pad_stub, box, control):
    def load(reg, address):
        return f"lis {reg},{address >> 16}\nori {reg},{reg},{address & 65535}\n"

    asm = folder / "input-adapter.S"
    asm.write_text(
        '.section .pad,"ax"\n.global padShim\npadShim:\n'
        "mflr 0\nstw 0,4(1)\nstwu 1,-32(1)\nstw 31,28(1)\nmr 31,3\n"
        + load(4, box)
        + "lwz 12,0(4)\ncmpwi 12,0\nbeq 5f\nlwz 3,4(4)\nlwz 5,12(4)\nlwz 4,8(4)\n"
          "mtctr 12\nbctrl\n"
        + load(4, box)
        + "stw 3,16(4)\nli 0,0\nstw 0,0(4)\n"
          "5:\nlwz 5,48(4)\naddi 5,5,1\nstw 5,48(4)\nmr 3,31\n"
        + load(4, control)
        + "li 5,12\nmtctr 5\n"
          "6:\nlwz 5,0(4)\nstw 5,0(3)\naddi 4,4,4\naddi 3,3,4\nbdnz 6b\n"
          "li 3,0\nlwz 31,28(1)\nlwz 0,36(1)\naddi 1,1,32\nmtlr 0\nblr\n",
        encoding="ascii",
    )
    layout = folder / "input-adapter.ld"
    layout.write_text(f"SECTIONS {{ . = {pad_stub:#x}; .pad : {{ *(.pad) }} }}", encoding="ascii")
    obj, exe = asm.with_suffix(".o"), asm.with_suffix(".elf")
    subprocess.run([ROOT / "toolchain/clang++.exe", "--target=powerpc-gecko-ibm-kuribo-eabi",
                    "-c", asm, "-o", obj], check=True)
    subprocess.run([ROOT / "toolchain/ld.lld.exe", "-T", layout, "-o", exe, obj], check=True)
    with exe.open("rb") as stream:
        shim = ELFFile(stream).get_section_by_name(".pad").data()
    if len(shim) >= 0x800:
        raise ValueError("Controller adapter exceeds its reserved test span")
    adapter = bytearray(0xc00)
    adapter[:len(shim)] = shim
    for player in range(1, 4):
        adapter[control - pad_stub + player * 12 + 10] = 255
    return adapter


def compiled_layout(folder):
    source = folder / "menu-layout.cpp"
    source.write_text(
        '#define private public\n#include "susamune/menu.hxx"\n#include "susamune/records.hxx"\n'
        'extern "C" const unsigned int menuLayout[] = {sizeof(Menu), __builtin_offsetof(Menu,mShown),'
        '__builtin_offsetof(Menu,mCurTab), __builtin_offsetof(Menu,mNumTabs),'
        '__builtin_offsetof(Menu,mTabs), __builtin_offsetof(Menu,mToastBuf),'
        'Records::ACH_GHASTLY, Records::STAT_GHOSTS_SAVED};\n',
        encoding="ascii",
    )
    obj = source.with_suffix(".o")
    subprocess.run([ROOT / "toolchain/clang++.exe", "--target=powerpc-gecko-ibm-kuribo-eabi",
                    "-std=c++17", "-fno-exceptions", "-fno-rtti", "-DIS_EMULATOR=1",
                    "-DSUSAMUNE_VERSION_PAL=1", "-I", ROOT / "include", "-I",
                    ROOT / "include/JSystem", "-c", source, "-o", obj], check=True)
    with obj.open("rb") as stream:
        elf = ELFFile(stream)
        span = elf.get_section_by_name(".symtab").get_symbol_by_name("menuLayout")[0]
        values = struct.unpack_from(">8I", elf.get_section(span["st_shndx"]).data(), span["st_value"])
    return values[:6], values[6:]


def prepare(args, folder):
    manifest, cold, symbols, protected, verified = verify_build(args.build, "pal")
    retail, _, extents, _, disc = read_disc(args.iso, "pal")
    assets = dolphin_ghost_assets.extract(args.iso)
    native, native_receipt = checked_image(args.build / "dolphin-native")
    changed, payloads, size, production = plan_dol(retail, manifest, cold, symbols, protected, assets, native)
    data = bytearray(retail + bytes(size - len(retail)))
    for offset, payload in (*changed.items(), *payloads):
        data[offset:offset + len(payload)] = payload

    pad_stub = manifest["base_addr"] + 0xbf400
    box, control = pad_stub + 0xb00, pad_stub + 0xb80
    instrumented = Dol(data)
    instrumented.add(pad_stub, build_adapter(folder, pad_stub, box, control), True)
    pad_site = symbols["read__10JUTGamePadFv"] + 0x1c
    at = instrumented.offset(pad_site)
    if struct.unpack_from(">I", instrumented.data, at)[0] != branch(pad_site, symbols["PADRead"]):
        raise ValueError("Retail PADRead instruction does not match the known adapter site")
    pad_word = branch(pad_site, pad_stub)
    struct.pack_into(">I", instrumented.data, at, pad_word)
    target, _ = unused_disc_span(extents, len(instrumented.data), args.iso.stat().st_size)
    image = folder / "input.iso"
    shutil.copyfile(args.iso, image)
    with image.open("r+b") as stream:
        stream.seek(0x420)
        stream.write(struct.pack(">I", target))
        stream.seek(target)
        stream.write(instrumented.data)
    (folder / "symbols.txt").write_text("".join(f"{a:08x} T {n}\n" for n, a in symbols.items()))
    menu_layout, recording_progress = compiled_layout(folder)
    info = {
        "cold_base": manifest["cold_image"]["vma"], "cold_bytes": len(cold),
        "cold_sha256": hashlib.sha256(cold).hexdigest(),
        "pad_stub": pad_stub, "box": box, "control": control, "pad_site": pad_site, "pad_word": pad_word,
        "menu_layout": menu_layout, "production_bootstrap": production,
        "production_build": verified, "disc": disc,
    }
    (folder / "fixture.json").write_text(json.dumps(info, indent=2))
    return info, native, native_receipt["base"], recording_progress


class RecordingRuntime(Runtime):
    def __init__(self, dolphin, folder, info, native, native_base, card):
        super().__init__(dolphin, folder, info)
        self.native = native
        self.native_base = native_base
        self.card = card

    def start(self):
        write = Path.write_text

        def configured(path, value, *args, **kwargs):
            if path.name == "Dolphin.ini" and path.is_relative_to(self.folder):
                value = core_options(value, {
                    "FastDiscSpeed": "True", "SerialPort1": "12", "RAMOverrideEnable": "True",
                    "MEM1Size": "33554432", "SlotA": "255", "SlotB": "8",
                    "GCIFolderBPath": (self.card / "USA").as_posix(), "GCIFolderBPathOverride": "",
                })
            return write(path, value, *args, **kwargs)

        with patch.object(Path, "write_text", configured):
            super().start()

    def validate_fixture(self):
        until = time.monotonic() + 25
        while self.fake is None:
            self.alive(until)
            for base, size in self.regions():
                if size >= 0x2000000 and self.host_read(
                        base + self.info["cold_base"] - 0x70000000, self.info["cold_bytes"], False):
                    cold = self.host_read(base + self.info["cold_base"] - 0x70000000,
                                          self.info["cold_bytes"], False)
                    if hashlib.sha256(cold).hexdigest() == self.info["cold_sha256"]:
                        self.fake = base
                        break
            time.sleep(.05)
        proof = self.info["production_bootstrap"]
        if hashlib.sha256(self.read(proof["bootstrap_address"], proof["bootstrap_bytes"])).hexdigest() != proof["bootstrap_sha256"]:
            raise ValueError("Production bootstrap changed")
        if self.read(self.native_base, len(self.native)) != self.native:
            raise ValueError("Native service image differs after boot")
        self.evidence.update(production_bootstrap_identical=True, cold_payload_verified_after_copy=True,
                             native_service_image_verified=True)

    def call(self, name, *args):
        prefixes = ("capturing__14GhostRecording", "ownedRun__10GhostTrace", "slotInfo__16SavestateManager",
                    "displaying__21GhostComparisonNative", "generation__17GhostStageContext",
                    "count__5ILing", "ghostBrowseFilter__5ILing", "requestExplicitILStart__9WarpWheel",
                    "enabled__14GhostRecording", "recording__10GhostTrace", "totalCount__12GhostStorage",
                    "catalogReady__12GhostStorage", "statusText__12GhostStorage", "status__17GhostWorldRuntime",
                    "unlocked__7Records", "stat__7Records", "playbackInfo__5Ghost", "title__")
        if not name.startswith(prefixes) or len(args) > 3:
            raise ValueError("Call outside owned test symbol set")
        names = [s for s in self.symbols if s.startswith(name)]
        if len(names) != 1 or self.u32(self.callbox):
            raise ValueError((name, names, "Unexpected or busy test adapter"))
        self.write(self.callbox + 4, struct.pack(">4I", *(list(args) + [0] * (3 - len(args)) + [0xffffffff])))
        self.write(self.callbox, struct.pack(">I", self.symbols[names[0]]))
        until = time.monotonic() + 10
        while self.u32(self.callbox):
            self.alive(until)
            time.sleep(.01)
        return self.u32(self.callbox + 16)

    def wait(self, label, condition, seconds=90):
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            self.alive(until)
            value = condition()
            if value:
                return value
            time.sleep(.05)
        status = self.text(self.call("statusText__12GhostStorage"))
        raise TimeoutError(f"{label}: {status}, {self.state()}")

    def select_stage(self, stage):
        def scene_ready():
            state = self.state()
            if state["scene"] == stage and state["state"] == 4 and state["stage_setup"]:
                self.feed(duration=1.0)
                return state
            self.feed(START, duration=.10)
            return False

        if stage != 0x0f00:
            key = (stage >> 8) + 1 | (((stage & 255) + 1) << 8)
            entry = next(i for i in range(self.call("count__5ILing"))
                         if (self.call("ghostBrowseFilter__5ILing", i) & 0xffff) == key)
            if not self.call("requestExplicitILStart__9WarpWheel", entry):
                raise ValueError(f"Could not start test scene {stage:#04x}")
        self.wait(f"enter scene {stage:#04x}", scene_ready)

    def exercise_ram_load(self):
        def position():
            mario = self.u32(self.symbols["gpMarioOriginal"])
            return struct.unpack(">3f", self.read(mario + 16, 12))

        self.feed(duration=.45)
        saved = position()
        self.feed(0x0001)  # D-pad Left saves a RAM state.
        self.feed(x=-90, duration=1)
        later = position()
        def distance(points):
            return sum((a-b)**2 for a,b in zip(saved, points))
        if distance(later) <= 144:
            raise ValueError("Mario did not leave the saved point")
        self.feed(0x0002)  # D-pad Right loads it.
        self.wait("Mario returned to the RAM state", lambda: distance(position()) < 144, 20)
        self.wait("ghost recording continued after RAM load", lambda: self.call("recording__10GhostTrace"), 20)
        self.feed(x=55, duration=.6)
        return {"saved_position": saved, "before_load": later}

    def open_ghosts(self):
        self.feed(Y | START, duration=.35)
        if not self.menu()["shown"]:
            raise ValueError("Controller did not open menu")
        for _ in range(self.menu()["count"]):
            view = self.menu()
            if self.tab_title(view["tab_object"]) == "Ghosts":
                return view["tab_object"]
            self.feed(R)
        raise ValueError("Controller navigation did not reach Ghosts")

    def latest_race(self):
        self.feed(Y | START)
        if self.menu()["shown"]:
            raise ValueError("Controller did not close menu before instant restart")
        self.feed(B | D_UP)
        scratch = self.info["pad_stub"] + 0xa40

        def info():
            if not self.call("playbackInfo__5Ghost", scratch):
                return None
            samples, _, _, _, _, area, episode, completed, pinned, _ = struct.unpack(
                ">5IBBBBI", self.read(scratch, 28))
            if samples and not pinned and (area << 8 | episode) == TARGET_STAGE:
                return {"samples": samples, "completed": bool(completed), "pinned": False}
            return None

        return self.wait("un-pinned Race latest target on retry", info)

    def replay_status(self):
        scratch = self.info["pad_stub"] + 0xa40
        self.call("status__17GhostWorldRuntime", scratch)
        return struct.unpack(">32I", self.read(scratch, 128))


def read_recording(card):
    for path in card.rglob("*.gci"):
        try:
            raw = path.read_bytes()
            key, name = identity(raw)
        except (FileNotFoundError, PermissionError, ValueError):
            # Dolphin can hold or replace the GCI while flushing it.
            continue
        if key == b"GMSPSU" and name.startswith(b"ms_p") and raw[64:68] == MANIFEST_MAGIC:
            bytes_, = struct.unpack_from(">I", raw, 64 + 224)
            start = 64 + 256
            body = raw[start:start + bytes_]
            if len(body) == bytes_ and body.startswith(TRACE_MAGIC) and body[-32:-28] == b"DONE":
                return {"file": name.decode("ascii"), "trace_bytes": bytes_, "flags": struct.unpack_from(">I", raw, 64+28)[0], "sha256": hashlib.sha256(body).hexdigest()}
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dolphin", type=Path, required=True)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--iso", type=Path, required=True, help="Clean PAL Sunshine disc")
    parser.add_argument("--output", type=Path, required=True, help="New folder below this checkout's build folder")
    parser.add_argument("--race-latest", action="store_true", help="Also verify automatic pose racing on an instant retry")
    parser.add_argument("--ram-load", action="store_true", help="Save and reload a RAM state inside the recorded take")
    args = parser.parse_args()
    if args.ram_load and args.race_latest:
        parser.error("Use separate runs for clean pose racing and a TAS checkpoint replay")
    folder = args.output.resolve()
    if not folder.is_relative_to((ROOT / "build").resolve()) or folder.exists():
        parser.error("Output must be a new folder below this checkout's build directory")
    for key in ("dolphin", "build", "iso"):
        setattr(args, key, getattr(args, key).resolve())

    folder.mkdir(parents=True)
    receipt = {"scope": "Standard PAL Dolphin, real Slot B GCI library, normal controller Save latest and Watch"}
    card = folder / "card"
    for region in ("USA", "EUR"):
        (card / region).mkdir(parents=True)
    try:
        info, native, native_base, (achievement, stat) = prepare(args, folder)
        receipt["production_build"] = info["production_build"]
        for phase in (0, 1):
            info["keep_test_iso"] = not phase
            game = RecordingRuntime(args.dolphin, folder, info, native, native_base, card)
            try:
                with game:
                    game.select_stage(0x0f00)
                    game.wait("native recorder ready", lambda: game.call("enabled__14GhostRecording"))
                    game.select_stage(TARGET_STAGE if not phase else OTHER_STAGE)
                    game.wait("personal library scanned", lambda: game.call("catalogReady__12GhostStorage"))
                    if not phase:
                        game.wait("real run recording", lambda: game.call("recording__10GhostTrace"))
                        game.feed(x=90, duration=.7)
                        if args.ram_load:
                            receipt["ram_load"] = game.exercise_ram_load()
                        tab = game.open_ghosts()
                        game.feed(cx=90)
                        game.feed(cy=90)
                        if game.u32(tab + 4) != 9:
                            raise ValueError("Controller did not select Save latest ghost")
                        game.feed(A)
                        if not game.read(tab + 10, 1)[0]:
                            raise ValueError(f"Save latest ghost confirmation did not open: {game.menu()}")
                        game.feed(A)
                        game.wait("save visible in personal library", lambda: game.call("totalCount__12GhostStorage", 0) == 1)
                        receipt["saved"] = game.wait("GCI is on disk", lambda: read_recording(card), seconds=35)
                        if args.ram_load and (receipt["saved"]["flags"] & 0x23) != 0x23:
                            raise ValueError("Saved replay is missing its assisted/savestate/TAS provenance")
                        # Let the separate achievement journal finish its queued write.
                        game.wait("ghost achievement awarded", lambda: game.call("unlocked__7Records", achievement))
                        game.feed(duration=3.0)
                        if args.race_latest:
                            receipt["race_latest"] = game.latest_race()
                    else:
                        receipt["reopened"] = game.call("totalCount__12GhostStorage", 0) == 1
                        receipt["achievement_reopened"] = (
                            game.call("unlocked__7Records", achievement) == 1
                            and game.call("stat__7Records", stat) == 1
                        )
                        if not receipt["reopened"] or not receipt["achievement_reopened"]:
                            raise ValueError("Ghost library or its achievement did not survive reboot")
                        tab = game.open_ghosts()
                        game.feed(cx=90)
                        if game.u32(tab + 4) != 10:
                            raise ValueError("Controller did not select the first personal recording")
                        game.feed(A)
                        game.feed(Y)
                        def done():
                            status = game.replay_status()
                            if status[3]:
                                raise ValueError(f"Replay reported check {status[3]} ({status[4]}), status={status}")
                            return status if status[2] and not status[1] and status[10] > 0 else None
                        status = game.wait("saved replay completes from disk", done, seconds=180)
                        receipt["watch"] = {"played_frames": status[10], "source_frames": status[8]}
                        receipt["complete"] = True
            finally:
                receipt[f"process_{phase}"] = game.evidence
    except Exception as error:
        receipt["error"] = str(error)
        raise
    finally:
        (folder / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
        (folder / "input.iso").unlink(missing_ok=True)


if __name__ == "__main__":
    main()
