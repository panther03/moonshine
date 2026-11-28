"""Convert complete, self-contained MSGT traces and Moonshine's Dolphin card format."""
from __future__ import annotations

import hashlib
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory
import zlib

from setup_dolphin_data import BLOCK

MANIFEST_BYTES = 256
MAX_BODY_BYTES = 2043 * BLOCK - MANIFEST_BYTES
WATCH_BYTES = 0x7a0000  # DolphinTrace::kImageCapacity
MODE, CODEC = 3, 2
PROFILES = (0, 1, 2, 3, 5)
GAME_REGION = {0x474d534a: 0, 0x474d5345: 1, 0x474d5350: 2}
MANIFEST_MAGIC, TRACE_MAGIC, FOOTER_MAGIC = b"MSGM", b"MSTR", b"DONE"
SHARED_MASK, SHARED_RUN = 0xc0000000, 0x40000000
PROVENANCE_TAG, PROVENANCE_MASK = 0x50525631, 0x27
TIMING_TAG, MAX_QF = 0x4d535431, 0x7fffffff


def _load_inspector():
    here = Path(__file__).resolve().parent
    path = here / "inspect_msgt.py"
    if not path.is_file():
        path = here.parent / "ghost_trace" / "inspect_trace.py"
    spec = spec_from_file_location("moonshine_msgt_inspector", path)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_inspector = _load_inspector()


def word(data, offset):
    return struct.unpack_from(">I", data, offset)[0]


def put(buffer, offset, value):
    struct.pack_into(">I", buffer, offset, value)


def read_body(path):
    # Keep the validation and use on the same bounded byte snapshot.
    with path.open("rb") as stream:
        body = stream.read(WATCH_BYTES + 1)
    if not 128 <= len(body) <= WATCH_BYTES:
        raise ValueError("MSGT cannot fit in Dolphin's replay buffer")
    return body


def inspect_body(body):
    if not 128 <= len(body) <= MAX_BODY_BYTES:
        raise ValueError("MSGT cannot fit on a Dolphin memory card")
    with TemporaryDirectory(prefix="moonshine-msgt-") as folder:
        copy = Path(folder) / "recording.msgt"
        copy.write_bytes(body)
        info = _inspector.inspect(copy)
    scene = info["start_scene"]
    flags = info["run_flags"]
    if (info["version"] != 3 or not info["standalone_replay"] or not info["boot_nonce"]
            or not info["chunks"] or not info["frames"] or not info["capabilities"] & 0x20000
            or scene >> 8 > 0x3c or scene & 255 > 9
            or flags & ~PROVENANCE_MASK or flags & 0x20 and not flags & 1
            or flags & 6 and flags & 0x21 != 0x21):
        raise ValueError("Expected a complete, self-contained MSGT recording")
    return info


def name_for(profile, nonce, run):
    if profile not in PROFILES or not nonce or not run:
        raise ValueError("Invalid Dolphin ghost identity")
    return f"ms_p{profile}_{nonce:08x}{run:08x}".encode("ascii")


def timed_duration(footer):
    tag, duration, reserved = struct.unpack_from(">3I", footer, 20)
    return duration if tag == TIMING_TAG and 0 < duration <= MAX_QF and reserved == 0 else 0


def shared_identity(body):
    run, tag = word(body, 20), word(body, 40)
    return run & SHARED_MASK == SHARED_RUN and run != SHARED_RUN and tag == PROVENANCE_TAG


def shared_duration(body, filename):
    footer = body[-32:]
    if duration := timed_duration(footer):
        return duration
    if any(footer[20:]):
        raise ValueError("Invalid timing metadata in Wii MSGT export")
    match = re.search(r"_([0-9]{4,12})\[[0-9a-f]{8}\]\.msgt\Z", filename, re.IGNORECASE)
    if match:
        digits = match[1]
        remainder = int(digits[-5:])
        if remainder < 60000:
            millis = int(digits[:-5] or "0") * 60000 + remainder
            duration = (millis * 120 + 1000) // 1001
            if 0 < duration <= MAX_QF:
                return duration
    raise ValueError("MSGT duration unavailable. Export it again from Moonshine or keep its suggested filename.")


def manifest_crc(manifest):
    return zlib.crc32(manifest[:12] + b"\0" * 4 + manifest[16:])


def imported_payload(body, info, region, profile, filename):
    if GAME_REGION.get(info["game_id"]) != region or not shared_identity(body):
        raise ValueError("Select a self-contained MSGT export from the same game region")
    nonce, run = info["boot_nonce"], info["run"]
    name = name_for(profile, nonce, run)
    duration = shared_duration(body, filename)
    title = Path(filename).stem.encode("ascii", "replace")
    title = bytes(byte for byte in title if 32 <= byte <= 126 and byte not in (47, 92))[:48].strip()
    title = title or b"Imported MSGT"

    manifest = bytearray(MANIFEST_BYTES)
    struct.pack_into(">4sHH", manifest, 0, MANIFEST_MAGIC, 1, MANIFEST_BYTES)
    fields = {8: MANIFEST_BYTES, 16: nonce, 20: run, 24: info["capabilities"],
              28: info["run_flags"], 32: info["game_id"], 48: 0xffffffff,
              52: 0xffffffff, 60: duration, 64: duration, 68: info["frames"],
              84: nonce, 88: run, 224: len(body), 228: info["chunks"],
              232: word(body, 60), 236: _inspector.checksum(body[-32:]), 240: run}
    for offset, value in fields.items():
        put(manifest, offset, value)
    scene = info["start_scene"]
    manifest[37:41] = bytes((region, profile, MODE, CODEC))
    manifest[43:47] = bytes((4, scene >> 8, scene & 255, 255))
    manifest[93], manifest[95] = len(title), 1
    manifest[120:120 + len(title)] = title
    put(manifest, 12, manifest_crc(manifest))
    return name, bytes(manifest) + body


def export_payload(payload, owner, name):
    manifest = payload[:MANIFEST_BYTES]
    if (len(manifest) != MANIFEST_BYTES or
            struct.unpack_from(">4sHHI", manifest) != (MANIFEST_MAGIC, 1, MANIFEST_BYTES, MANIFEST_BYTES)
            or word(manifest, 12) != manifest_crc(manifest)):
        raise ValueError("Invalid saved MSGT metadata")
    nonce, run = word(manifest, 16), word(manifest, 20)
    size = word(manifest, 224)
    if (128 > size or size > MAX_BODY_BYTES or
            len(payload) != (MANIFEST_BYTES + size + BLOCK - 1) // BLOCK * BLOCK
            or name != name_for(manifest[38], nonce, run)
            or owner != manifest[32:36] + b"SU"
            or GAME_REGION.get(word(manifest, 32)) != manifest[37]
            or tuple(manifest[39:41]) != (MODE, CODEC)):
        raise ValueError("Saved MSGT metadata differs from the card file")
    body = payload[MANIFEST_BYTES:MANIFEST_BYTES + size]
    info = inspect_body(body)
    expected = (word(manifest, 32), nonce, run, word(manifest, 24), word(manifest, 228),
                word(manifest, 232), word(manifest, 236), word(manifest, 28) & PROVENANCE_MASK)
    observed = (info["game_id"], info["boot_nonce"], info["run"], info["capabilities"],
                info["chunks"], word(body, 60), _inspector.checksum(body[-32:]), info["run_flags"])
    if expected != observed:
        raise ValueError("Saved MSGT metadata differs from the recording")
    duration = word(manifest, 64)
    if (not 0 < duration <= MAX_QF
            or word(manifest, 60) > MAX_QF
            or word(manifest, 60) - word(manifest, 56) != duration):
        raise ValueError("Invalid saved MSGT duration")
    if shared_identity(body) and timed_duration(body[-32:]) == duration:
        return body
    return portable_body(body, info, duration)


def portable_body(body, info, duration):
    # Use a deterministic portable identity so re-exporting a recording is idempotent.
    digest = hashlib.sha256(b"Moonshine shared MSGT\0" + struct.pack(">I", duration) + body).digest()
    nonce, run = struct.unpack_from(">2I", digest)
    nonce = nonce or 1
    run = SHARED_RUN | ((run & ~SHARED_MASK) or 1)
    output = bytearray(body)
    put(output, 16, nonce)
    put(output, 20, run)
    put(output, 36, info["run_flags"])
    put(output, 40, PROVENANCE_TAG)
    put(output, 60, _inspector.checksum(output[:60]))

    # inspect_body() already checked every chunk boundary and packed block.
    cursor = 64
    for _ in range(info["chunks"]):
        raw, codec = word(body, cursor + 8), word(body, cursor + 24)
        put(output, cursor, run)
        cursor += 32
        if not codec:
            cursor += raw
            continue
        while raw:
            block_bytes, stored = struct.unpack_from(">2I", body, cursor)
            raw -= block_bytes
            cursor += 8 + (stored & 0x7fffffff)
    put(output, cursor + 4, run)
    struct.pack_into(">3I", output, cursor + 20, TIMING_TAG, duration, 0)
    return bytes(output)
