"""Deterministic V4 boot transport; runtime savestate encoding is unchanged."""
from pathlib import Path
from collections import Counter, deque
from functools import lru_cache
import re
import struct
import zlib

from lz4.block import compress as compress_lz4

ROOT = Path(__file__).resolve().parents[1]


def shared_define(name, header="mod_bin.h"):
    source = (ROOT / "include/susamune" / header).read_text()
    match = re.search(r"^#define\s+" + re.escape(name) + r"\s+(0x[0-9a-fA-F]+|[0-9]+)u?\b", source, re.M)
    if not match:
        raise ValueError(f"Missing shared constant {name}")
    return int(match[1], 0)


MAGIC, VERSION, HEADER, DESCRIPTOR = shared_define("SUSAMUNE_MOD_MAGIC"), shared_define("SUSAMUNE_MOD_VERSION_V4"), 64, 32
RAW, QUICK, XIP = range(3)
GAMES = {name: shared_define("SUSAMUNE_MOD_GAME_ID_" + name.upper()) for name in ("jp", "us", "pal")}
BASES = {game: shared_define("SUSAMUNE_MOD_BASE_" + name.upper()) for name, game in GAMES.items()}
CAPS = ((0, shared_define("SUSAMUNE_MOD_MEM1_WORKING_CAP_SIZE")),
        (shared_define("SUSAMUNE_MOD_UPPER_OFFSET"), shared_define("SUSAMUNE_MOD_UPPER_SIZE")))
ARENA = shared_define("SUSAMUNE_MOD_REGION_SIZE") + shared_define("SUSAMUNE_DEBUG_STACK_SIZE")
STAGE = shared_define("SUSAMUNE_MEM2_MODBIN_PPC_BASE", "mem2_map.h")
CEILING = shared_define("SUSAMUNE_MOD_STAGED_FILE_MAX_SIZE", "mem2_map.h")
DOLPHIN_CEILING = shared_define("SUSAMUNE_MOD_DOLPHIN_STAGED_FILE_MAX_SIZE", "mem2_map.h")
COMPACT_CEILING = shared_define("SUSAMUNE_MOD_COMPACT_STAGED_FILE_MAX_SIZE", "mem2_map.h")
COMPACT_SHADOW = shared_define("SUSAMUNE_MOD_V4_COMPACT_SHADOW_ID", "mod_v4.h")
BLOCK = 0x20000
BOOT_BLOCK = 0x80000


def menu_base(flags, prefix):
    environment = "DOLPHIN" if flags else "CONSOLE"
    return shared_define(prefix + environment + "_PPC_BASE", "mem2_map.h")


def menu_capacity(flags, target):
    for prefix in ("SUSAMUNE_MENU_CODE_", "SUSAMUNE_UPPER_MENU_CODE_", "SUSAMUNE_TRACE_MENU_CODE_"):
        if target == menu_base(flags, prefix):
            return shared_define(prefix+"SIZE", "mem2_map.h")
    return 0


def align32(value):
    return (value + 31) & ~31


def stage(flags):
    if type(flags) is not int or flags not in (0, 1):
        raise ValueError("invalid environment")
    return shared_define("SUSAMUNE_MOD_DOLPHIN_STAGING_PPC_BASE") if flags else STAGE


def _extension(output, length):
    while length >= 255:
        output.append(255)
        length -= 255
    output.append(length)


def _lz4(raw, depth=1, lazy=False):
    output, positions = bytearray(), {}
    anchor = cursor = 0

    def remember(offset):
        key = raw[offset:offset + 4]
        if key not in positions:
            positions[key] = deque(maxlen=depth)
        positions[key].append(offset)

    def match(offset):
        key = raw[offset:offset + 4]
        previous, length = None, 3
        for candidate in reversed(positions.get(key, ())):
            if offset - candidate > 65535:
                break
            if length >= 4 and raw[candidate + length] != raw[offset + length]:
                continue
            amount = 4
            while offset + amount < len(raw) - 5 and raw[candidate + amount] == raw[offset + amount]:
                amount += 1
            if amount > length:
                previous, length = candidate, amount
        return previous, length

    # The last match starts at least 12 bytes before the end; five final literals remain.
    while cursor <= len(raw) - 12:
        previous, length = match(cursor)
        remember(cursor)
        if previous is None:
            cursor += 1
            continue
        # One literal may expose a substantially longer overlapping match.
        if lazy and cursor < len(raw) - 12 and match(cursor + 1)[1] > length + 1:
            cursor += 1
            continue
        literals = cursor - anchor
        output.append((min(literals, 15) << 4) | min(length - 4, 15))
        if literals >= 15:
            _extension(output, literals - 15)
        output.extend(raw[anchor:cursor])
        output.extend(struct.pack("<H", cursor - previous))
        if length >= 19:
            _extension(output, length - 19)
        end = cursor + length
        for offset in range(cursor + 1, end):
            remember(offset)
        cursor = anchor = end
    literals = len(raw) - anchor
    output.append(min(literals, 15) << 4)
    if literals >= 15:
        _extension(output, literals - 15)
    output.extend(raw[anchor:])
    return bytes(output)


def _encode_quick(raw, block_size=BLOCK, *, exhaustive=True):
    raw = bytes(raw)
    if block_size not in (BLOCK, BOOT_BLOCK):
        raise ValueError("Unsupported boot block size")
    if not raw:
        raise ValueError("Quick requires nonempty initialized data")
    output = bytearray(struct.pack(">2I", 0x4D534C34, block_size))
    for start in range(0, len(raw), block_size):
        block = raw[start:start + block_size]
        native = compress_lz4(block, mode="high_compression", compression=12, store_size=False)
        # Try the older match searches if the build needs the extra staging room.
        encoded = min((_lz4(block), _lz4(block, 4), _lz4(block, 32),
                       _lz4(block, 512, lazy=True), native), key=len) if exhaustive else native
        plain = len(encoded) >= len(block)
        payload = block if plain else encoded
        output.extend(struct.pack(">2I", len(block), len(payload) | (0x80000000 if plain else 0)))
        output.extend(payload)
    result = bytes(output)
    if decode_quick(result, len(raw)) != raw:
        raise ValueError("Boot compression failed its round trip")
    return result


def branch_filter(raw, decode=False):
    result = bytearray(raw)
    for offset in range(0, len(result) - 3, 4):
        word = struct.unpack_from(">I", result, offset)[0]
        if word & 0xFC000003 == 0x48000001:
            address = word - offset if decode else word + offset
            struct.pack_into(">I", result, offset, (word & 0xFC000003) | (address & 0x03FFFFFC))
    return bytes(result)


def encode_quick(raw, *, exhaustive=True):
    return _encode_quick_image(bytes(raw), exhaustive)


# Release verification may request the same region image several times.
@lru_cache(maxsize=32)
def _encode_quick_image(raw, exhaustive):
    candidates = []
    for block_size in ((BLOCK, BOOT_BLOCK) if len(raw) > BLOCK else (BLOCK,)):
        candidates.append(_encode_quick(raw, block_size, exhaustive=exhaustive))
        if not len(raw) & 3:
            filtered = bytearray(_encode_quick(branch_filter(raw), block_size, exhaustive=exhaustive))
            filtered[:4] = struct.pack(">I", 0x4D534C35)
            candidates.append(bytes(filtered))
    result = min(candidates, key=len)
    if decode_quick(result, len(raw)) != raw:
        raise ValueError("Boot compression differs from the initialized image")
    return result


def _encode_dictionary(payload):
    # The dictionary keeps the boot decoder small and preserves the LZ4 stream.
    # A zero bit selects one of 32 common bytes, a one bit prefixes a literal.
    counts = Counter(payload)
    dictionary = sorted(range(256), key=lambda value: (-counts[value], value))[:32]
    indices = {value: i for i, value in enumerate(dictionary)}
    bits = count = 0
    out = bytearray(struct.pack(">I", len(payload)) + bytes(dictionary))
    for value in payload:
        if value in indices:
            width, code = 6, indices[value]
        else:
            width, code = 9, 256 | value
        bits = (bits << width) | code
        count += width
        while count >= 8:
            count -= 8
            out.append(bits >> count)
            bits &= (1 << count) - 1
    if count:
        out.append(bits << (8 - count))
    return bytes(out)


def _decode_dictionary(payload, raw):
    if len(payload) <= 36:
        raise ValueError("Invalid boot dictionary")
    length, = struct.unpack_from(">I", payload)
    dictionary = payload[4:36]
    if not 0 < length < raw or len(set(dictionary)) != 32:
        raise ValueError("Invalid boot dictionary header")
    data = payload[36:]
    bits = len(data) * 8
    at = 0
    decoded = bytearray()
    for _ in range(length):
        if at >= bits:
            raise ValueError("Truncated boot dictionary")
        index, shift = divmod(at, 8)
        first = data[index]
        literal = first & (0x80 >> shift)
        width = 9 if literal else 6
        if at + width > bits:
            raise ValueError("Truncated boot dictionary byte")
        word = first << 8
        if shift + width > 8:
            word |= data[index + 1]
        value = (word >> (16 - shift - width)) & ((1 << (width - 1)) - 1)
        decoded.append(value if literal else dictionary[value])
        at += width
    if bits - at >= 8 or (data[-1] & ((1 << (bits - at)) - 1)):
        raise ValueError("Noncanonical boot dictionary padding")
    return bytes(decoded)


def _lz4_matches(payload):
    cursor = position = 0

    def length(nibble):
        nonlocal cursor
        size = nibble
        if nibble == 15:
            while True:
                extra = payload[cursor]
                cursor += 1
                size += extra
                if extra != 255:
                    break
        return size

    while cursor < len(payload):
        token = payload[cursor]
        cursor += 1
        literals = length(token >> 4)
        cursor += literals
        position += literals
        if cursor == len(payload):
            break
        distance_at = cursor
        distance, = struct.unpack_from("<H", payload, cursor)
        cursor += 2
        count = length(token & 15) + 4
        yield position, count, distance, distance_at
        position += count


def _aligned_word_matches(raw):
    # PPC code shares register/immediate patterns at word boundaries. Keep the
    # search bounded and leave the five final literals required by LZ4.
    recent = {}
    for start in range(0, len(raw) - 12, 4):
        positions = recent.setdefault(raw[start:start + 4], [])
        limit = min(256, len(raw) - start - 5)
        for previous in reversed(positions):
            distance = start - previous
            if distance > 65535:
                break
            count = 4
            while (count + 8 <= limit and
                   raw[previous + count:previous + count + 8] == raw[start + count:start + count + 8]):
                count += 8
            while count < limit and raw[previous + count] == raw[start + count]:
                count += 1
            yield start, count, distance
        positions.append(start)
        if len(positions) > 8:
            del positions[0]


def _dictionary_parse(raw, baseline, word_matches=False):
    # Native parses offer different, overlapping matches. Price those matches
    # in dictionary bits, including the literal run between successive matches.
    frequent = {value for value, _ in Counter(baseline).most_common(32)}
    weight = [6 if value in frequent else 9 for value in range(256)]
    edges = {}

    def add_match(start, count, distance):
        price = weight[distance >> 8] + weight[distance & 255]
        lengths = edges.setdefault(start, {})
        if count not in lengths or price < lengths[count][0]:
            lengths[count] = price, distance

    def add_stream(payload):
        for start, count, distance, _ in _lz4_matches(payload):
            add_match(start, count, distance)

    add_stream(baseline)
    for level in (3, 8, 11):
        add_stream(compress_lz4(raw, mode="high_compression", compression=level, store_size=False))
    add_stream(compress_lz4(raw, mode="fast", store_size=False))
    if word_matches:
        for match in _aligned_word_matches(raw):
            add_match(*match)
    prefix = [0] * (len(raw) + 1)
    for i, byte in enumerate(raw):
        prefix[i + 1] = prefix[i] + weight[byte]
    infinity = 1 << 60
    cost = [infinity] * len(prefix)
    cost[0] = 0
    path = [None] * len(prefix)
    next_long, best_long, best_score = 0, None, infinity

    def extension_cost(size):
        return weight[255] * (size // 255) + weight[size % 255]

    def predecessors(start):
        nonlocal next_long, best_long, best_score
        # Keep every one-nibble literal run. For longer runs retain one
        # predecessor, estimating extensions at one 0xff per 255 literals.
        while next_long <= start - 15:
            prev = next_long
            next_long += 1
            if cost[prev] == infinity:
                continue
            score = (cost[prev] - prefix[prev]) * 255 - prev * weight[255]
            if score < best_score:
                best_score, best_long = score, prev
        options = [(cost[p] - prefix[p], start - p, p)
                   for p in range(max(0, start - 14), start + 1) if cost[p] != infinity]
        if best_long is not None:
            p = best_long
            options.append((cost[p] - prefix[p] + extension_cost(start - p - 15), 15, p))
        return options

    for start, lengths in sorted(edges.items()):
        options = predecessors(start)
        starts = {}
        for count, (offset_cost, distance) in lengths.items():
            # Moving a match boundary by up to one PPC word exposes alternative
            # adjacent matches without exploring every possible match length.
            for size in range(count, max(3, count - 4), -1):
                end = start + size
                nibble = min(size - 4, 15)
                if nibble not in starts:
                    starts[nibble] = min((bits + weight[lit << 4 | nibble], p)
                                         for bits, lit, p in options)
                bits, prev = starts[nibble]
                total = bits + prefix[start] + offset_cost
                if size >= 19:
                    total += extension_cost(size - 19)
                if total < cost[end]:
                    cost[end] = total
                    path[end] = prev, start, distance

    _, last = min((bits + weight[lit << 4], p) for bits, lit, p in predecessors(len(raw)))
    end = last
    selected = []
    while end:
        prev, start, distance = path[end]
        selected.append((prev, start, end, distance))
        end = prev
    output = bytearray()
    for prev, start, end, distance in reversed(selected):
        literals, match = start - prev, end - start - 4
        output.append(min(literals, 15) << 4 | min(match, 15))
        if literals >= 15:
            _extension(output, literals - 15)
        output.extend(raw[prev:start])
        output.extend(struct.pack("<H", distance))
        if match >= 15:
            _extension(output, match - 15)
    literals = len(raw) - last
    output.append(min(literals, 15) << 4)
    if literals >= 15:
        _extension(output, literals - 15)
    output.extend(raw[last:])
    return bytes(output)


@lru_cache(maxsize=16)
def _compact_quick(raw, previous):
    if decode_quick(previous, len(raw)) != raw:
        raise ValueError("Quick payload differs from the initialized image")
    best = previous
    filtered = branch_filter(raw)
    for block_size in ((BOOT_BLOCK, BLOCK) if len(raw) > BLOCK else (BLOCK,)):
        output = bytearray(struct.pack(">2I", 0x4D534435, block_size))
        for start in range(0, len(filtered), block_size):
            block = filtered[start:start + block_size]
            baseline = compress_lz4(block, mode="high_compression", compression=12, store_size=False)
            options = [baseline]
            for word_matches in (False, True):
                parsed = _dictionary_parse(block, baseline, word_matches)
                options.extend((parsed, _prefer_dictionary_offsets(parsed, block)))
            encoded = min((_encode_dictionary(p) for p in options if len(p) < len(block)),
                          key=len, default=block)
            if len(encoded) < len(block):
                output.extend(struct.pack(">2I", len(block), len(encoded)))
                output.extend(encoded)
            else:
                output.extend(struct.pack(">2I", len(block), len(block) | 0x80000000))
                output.extend(block)
        if len(output) < len(best):
            best = bytes(output)
    return best


def _prefer_dictionary_offsets(payload, raw):
    counts = Counter(payload)
    frequent = set(sorted(range(256), key=lambda value: (-counts[value], value))[:32])
    result = bytearray(payload)
    for offset, match, distance, distance_at in _lz4_matches(payload):
        lo, hi = distance & 255, distance >> 8
        score = (lo in frequent) + (hi in frequent)
        if score < 2:
            needle = raw[offset:offset + match]
            first = max(0, offset - 65535)
            end = offset + match - 1
            # Bounded searches keep repetitive blocks from delaying release builds.
            for _ in range(96):
                previous = raw.rfind(needle, first, end)
                if previous < 0:
                    break
                end = previous + match - 1
                distance = offset - previous
                low, high = distance & 255, distance >> 8
                candidate = (low in frequent) + (high in frequent)
                if candidate > score:
                    lo, hi, score = low, high, candidate
                    if score == 2:
                        break
            result[distance_at:distance_at + 2] = bytes((lo, hi))
    return bytes(result)


@lru_cache(maxsize=32)
def _dictionary_quick(packed, image=None):
    if packed[:4] != b"MSL5":
        return packed
    candidate = bytearray(b"MSD5" + packed[4:8])
    filtered = branch_filter(image) if image is not None else None
    cursor, offset = 8, 0
    while cursor < len(packed):
        raw, flags = struct.unpack_from(">2I", packed, cursor)
        size = flags & 0x7fffffff
        start = cursor + 8
        cursor = start + size
        begin, offset = offset, offset + raw
        if flags & 0x80000000:
            candidate.extend(packed[start - 8:cursor])
            continue
        payload = packed[start:cursor]
        encoded = _encode_dictionary(payload)
        if filtered is not None:
            # Equivalent match locations can lower the dictionary cost.
            for _ in range(3):
                rewritten = _prefer_dictionary_offsets(payload, filtered[begin:offset])
                improved = _encode_dictionary(rewritten)
                if len(improved) >= len(encoded):
                    break
                payload, encoded = rewritten, improved
        if len(encoded) >= raw:
            # The Quick framing still requires compressed blocks to be smaller.
            return packed
        candidate.extend(struct.pack(">2I", raw, len(encoded)))
        candidate.extend(encoded)
    return bytes(candidate) if len(candidate) < len(packed) else packed


def decode_quick(packed, expected):
    if (len(packed) < 8 or packed[:4] not in (b"MSL4", b"MSL5", b"MSD5") or
            struct.unpack_from(">I", packed, 4)[0] not in (BLOCK, BOOT_BLOCK) or (packed[:4] != b"MSL4" and expected & 3)):
        raise ValueError("Invalid Quick header")
    block_size = struct.unpack_from(">I", packed, 4)[0]
    cursor, result = 8, bytearray()
    while len(result) < expected:
        if len(packed) - cursor < 8:
            raise ValueError("Truncated Quick block")
        raw, size = struct.unpack_from(">2I", packed, cursor)
        cursor += 8
        plain, size = bool(size & 0x80000000), size & 0x7FFFFFFF
        if (raw != min(block_size, expected - len(result)) or not size or
                (size != raw if plain else size >= raw) or size > len(packed) - cursor):
            raise ValueError("Invalid Quick block lengths")
        payload = packed[cursor:cursor + size]
        cursor += size
        if plain:
            result.extend(payload)
            continue
        if packed[:4] == b"MSD5":
            payload = _decode_dictionary(payload, raw)
            size = len(payload)
        block, at = bytearray(), 0

        def length(initial):
            nonlocal at
            count = initial
            if initial == 15:
                while True:
                    if at == len(payload):
                        raise ValueError("Truncated LZ4 length")
                    extra = payload[at]
                    at += 1
                    count += extra
                    if extra != 255:
                        break
            return count

        while at < size:
            token = payload[at]
            at += 1
            literals = length(token >> 4)
            if literals > size - at or literals > raw - len(block):
                raise ValueError("LZ4 literals overrun")
            block.extend(payload[at:at + literals])
            at += literals
            if at == size:
                break
            if size - at < 2 or raw - len(block) < 12:
                raise ValueError("Invalid LZ4 match start")
            distance = int.from_bytes(payload[at:at + 2], "little")
            at += 2
            match = length(token & 15) + 4
            if not 0 < distance <= len(block) or match > raw - len(block) - 5:
                raise ValueError("Invalid LZ4 match")
            for _ in range(match):
                block.append(block[-distance])
        if len(block) != raw:
            raise ValueError("Wrong decoded LZ4 length")
        result.extend(block)
    if cursor != len(packed):
        raise ValueError("Trailing Quick data")
    return branch_filter(result, True) if packed[:4] != b"MSL4" else bytes(result)


class StagedFileTooLarge(ValueError):
    """A valid build image exceeds the staging reservation."""


def build_mod_v4(game, segments, writes, *, flags=0, cold=None, cold_vma=None,
                 menu_code=None, menu_vma=None, menu_code_low=None, menu_vma_low=None,
                 exhaustive=True, compact_shadow=False, dictionary_search=False, optimize_matches=False):
    if compact_shadow and flags:
        raise ValueError("Compact Shadow is Wii-only")
    source = stage(flags)
    if game not in BASES or len(segments) != 2:
        raise ValueError("unsupported game or segment count")
    if menu_code is not None and cold is None:
        raise ValueError("Menu extension requires the established cold image")
    if menu_code_low is not None and (menu_code is None or
            menu_vma != menu_base(flags, "SUSAMUNE_TRACE_MENU_CODE_") or
            menu_vma_low != menu_base(flags, "SUSAMUNE_MENU_CODE_")):
        raise ValueError("Lower code needs the fixed trace and lower destinations")
    count = (5 if menu_code_low is not None else 4 if menu_code is not None
             else 3 if cold is not None else 2)
    body = bytearray(count * DESCRIPTOR)
    descriptors = [None] * count
    hot_memory = 0

    def append(index, target, raw_size, memory, payload, kind):
        offset = len(body)
        body.extend(payload)
        body.extend(bytes(align32(len(body)) - len(body)))
        descriptors[index] = (target, raw_size, memory, offset, len(payload), kind, zlib.crc32(payload), 0)

    if cold is not None:
        cold = bytes(cold)
        expected = source + HEADER + count * DESCRIPTOR
        if not cold or len(cold) & 31 or cold_vma != expected:
            raise ValueError("cold image must be aligned and linked at its exact in-file VMA")
        append(2, expected, len(cold), len(cold), cold, XIP)
    elif cold_vma is not None:
        raise ValueError("cold VMA without image")
    for index, (segment, (offset, cap)) in enumerate(zip(segments, CAPS)):
        raw, memory = bytes(segment["raw"]), segment["memory_size"]
        if (segment["offset"] != offset or type(memory) is not int or
                not len(raw) <= memory <= cap or (len(raw) | memory) & 3):
            raise ValueError("hot segment exceeds its permitted MEM1 span")
        hot_memory += memory
        packed = segment.get("quick")
        if packed is None:
            append(index, offset, len(raw), memory, raw, RAW)
        else:
            packed = bytes(packed)
            if menu_code_low is not None:
                packed = _dictionary_quick(packed, raw if dictionary_search else None)
                if optimize_matches:
                    packed = _compact_quick(raw, packed)
            if not raw or decode_quick(packed, len(raw)) != raw:
                raise ValueError("Quick payload differs from the initialized image")
            append(index, offset, len(raw), memory, packed, QUICK)
    for index, code, address in ((3, menu_code, menu_vma), (4, menu_code_low, menu_vma_low)):
        if code is None:
            if address is not None:
                raise ValueError("Menu destination without image")
            continue
        raw = bytes(code)
        if not raw or len(raw) & 31 or len(raw) > menu_capacity(flags, address):
            raise ValueError("Menu code exceeds its fixed presentation span")
        packed = encode_quick(raw, exhaustive=exhaustive)
        if menu_code_low is not None:
            packed = _dictionary_quick(packed, raw if dictionary_search else None)
            if optimize_matches:
                packed = _compact_quick(raw, packed)
        if decode_quick(packed, len(raw)) != raw:
            raise ValueError("Menu code compression differs")
        append(index, address, len(raw), len(raw), packed, QUICK)
    code_size = len(body)
    for address, value in writes:
        if type(address) is not int or address & 3 or not 0x80000000 <= address < BASES[game]:
            raise ValueError("hook outside retail MEM1")
        if type(value) is not int or not 0 <= value <= 0xFFFFFFFF:
            raise ValueError("invalid hook value")
        body.extend(struct.pack(">2I", address, value))
    body.extend(bytes(align32(len(body)) - len(body)))
    for i, descriptor in enumerate(descriptors):
        struct.pack_into(">8I", body, i * DESCRIPTOR, *descriptor)
    header = bytearray(struct.pack(">16I", MAGIC, VERSION, game, BASES[game], code_size,
                                  len(writes), ARENA, hot_memory, count,
                                  zlib.crc32(body), 0, flags, shared_define("NIN_MEM2_DISC_CACHE_EXTRA_LAYOUT_ID", "mem2_map.h") if not flags else 0,
                                   COMPACT_SHADOW if compact_shadow else 0, 0, 0))
    struct.pack_into(">I", header, 40, zlib.crc32(header))
    result = bytes(header + body)
    ceiling = DOLPHIN_CEILING if flags else COMPACT_CEILING if compact_shadow else CEILING
    if len(result) > ceiling:
        raise StagedFileTooLarge(f"container is {len(result)} bytes, over reset-safe regional ceiling {ceiling}")
    return result
