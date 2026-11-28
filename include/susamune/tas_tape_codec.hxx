#ifndef SUSAMUNE_TAS_TAPE_CODEC_HXX
#define SUSAMUNE_TAS_TAPE_CODEC_HXX

#include "practice_input.h"
#include "tas_storage.h"

namespace TasTape {

struct Frame { SusamunePracticeInput input; unsigned int fingerprint; };
static_assert(sizeof(Frame) == SUSAMUNE_TAS_FRAME_BYTES, "TAS frame layout");

constexpr unsigned int kBlock = SUSAMUNE_TAS_BLOCK_FRAMES;
constexpr unsigned int kIndex = SUSAMUNE_TAS_INDEX_BYTES;
constexpr unsigned int kBytes = SUSAMUNE_TAS_BUFFER_BYTES;
constexpr unsigned int kInput = sizeof(SusamunePracticeInput);
constexpr unsigned int kInitialHash = 2166136261u;

inline unsigned int word(const unsigned char *p) {
    unsigned int value;
    __builtin_memcpy(&value, p, sizeof(value));
    return value;
}

inline void putWord(unsigned char *p, unsigned int value) {
    __builtin_memcpy(p, &value, sizeof(value));
}

inline unsigned int blockOffset(const unsigned char *tape, unsigned int block) {
    unsigned short offset;
    __builtin_memcpy(&offset, tape + sizeof(offset) * block, sizeof(offset));
    return offset;
}

inline void putBlockOffset(unsigned char *tape, unsigned int block, unsigned int offset) {
    const unsigned short value = static_cast<unsigned short>(offset);
    __builtin_memcpy(tape + sizeof(value) * block, &value, sizeof(value));
}

inline unsigned int lowBits(unsigned int count) {
    return count == 32 ? ~0u : (1u << count) - 1u;
}

inline unsigned int ones(unsigned int value) {
    value -= (value >> 1) & 0x55555555u;
    value = (value & 0x33333333u) + ((value >> 2) & 0x33333333u);
    return (((value + (value >> 4)) & 0x0f0f0f0fu) * 0x01010101u) >> 24;
}

inline unsigned int length(unsigned int mask, unsigned int count) {
    return 4 + 4 * count + kInput * ones(mask & lowBits(count));
}

inline unsigned int prefixBytes(const unsigned char *tape, unsigned int count) {
    if (!count) return kIndex;
    const unsigned int last = count - 1;
    const unsigned int offset = blockOffset(tape, last / kBlock);
    if (offset < kIndex || offset > kBytes - 4 || (offset & 3u)) return 0;
    const unsigned int end = offset + length(word(tape + offset), last % kBlock + 1);
    return end <= kBytes ? end : 0;
}

inline const unsigned char *inputAt(const unsigned char *block, unsigned int mask, unsigned int row) {
    const unsigned int used = mask & lowBits(row + 1);
    const unsigned int start = 31u - static_cast<unsigned int>(__builtin_clz(used));
    return block + 8 + start * 4 + kInput * (ones(used) - 1);
}

// A validated block always stores its first input before any repeats.
inline Frame frameAt(const unsigned char *tape, unsigned int frame) {
    const unsigned char *block = tape + blockOffset(tape, frame / kBlock);
    const unsigned int row = frame % kBlock, mask = word(block);
    Frame value;
    __builtin_memcpy(&value.input, inputAt(block, mask, row), kInput);
    value.fingerprint = word(block + 4 + 4 * row + kInput * ones(mask & lowBits(row)));
    return value;
}

inline bool sameInput(const void *a, const void *b) {
    const auto *x = static_cast<const unsigned char *>(a);
    const auto *y = static_cast<const unsigned char *>(b);
    return word(x) == word(y) && word(x + 4) == word(y + 4) && word(x + 8) == word(y + 8);
}

// The caller may truncate by passing the old tape's prefix byte count.
inline bool append(unsigned char *tape, unsigned int count, unsigned int &bytes,
                   const Frame &frame) {
    if (count >= SUSAMUNE_TAS_MAX_FRAMES) return false;
    const unsigned int block = count / kBlock, row = count % kBlock;
    unsigned int offset = bytes, mask = 0;
    bool changed = true;
    if (row) {
        offset = blockOffset(tape, block);
        mask = word(tape + offset) & lowBits(row);
        changed = !sameInput(&frame.input, inputAt(tape + offset, mask, row - 1));
    }
    const unsigned int end = bytes + (row ? 0u : 4u) + 4u + (changed ? kInput : 0u);
    if (end > kBytes) return false;
    if (!row) {
        putBlockOffset(tape, block, offset);
        bytes += 4;
    }
    putWord(tape + offset, mask | (changed ? 1u << row : 0));
    putWord(tape + bytes, frame.fingerprint);
    if (changed) __builtin_memcpy(tape + bytes + 4, &frame.input, kInput);
    bytes = end;
    return true;
}

inline unsigned int hashBytes(unsigned int hash, const void *p, unsigned int count) {
    const auto *bytes = static_cast<const unsigned char *>(p);
    for (unsigned int i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

// Inspect the stream before restore touches the live tape or its index.
inline bool inspect(const unsigned char *tape, unsigned int bytes, unsigned int count,
                    unsigned int *hash = nullptr, unsigned int prefix = 0,
                    unsigned int *prefixHash = nullptr) {
    if (!tape || bytes < kIndex || bytes > kBytes || count > SUSAMUNE_TAS_MAX_FRAMES ||
        prefix > count) return false;
    unsigned int consumed = kIndex, total = kInitialHash;
    if (prefixHash) *prefixHash = total;
    for (unsigned int first = 0; first < count; first += kBlock) {
        if (blockOffset(tape, first / kBlock) != consumed || bytes - consumed < 4) return false;
        const unsigned int mask = word(tape + consumed);
        const unsigned int rows = count - first < kBlock ? count - first : kBlock;
        const unsigned int size = length(mask, rows);
        if (!(mask & 1u) || size > bytes - consumed) return false;
        if (hash || prefixHash) {
            const unsigned char *p = tape + consumed + 4;
            Frame value;
            for (unsigned int row = 0; row < rows; ++row) {
                value.fingerprint = word(p);
                p += 4;
                if (mask & (1u << row)) {
                    __builtin_memcpy(&value.input, p, kInput);
                    p += kInput;
                }
                total = hashBytes(total, &value, sizeof(value));
                if (prefixHash && first + row + 1 == prefix) *prefixHash = total;
            }
        }
        consumed += size;
    }
    if (hash) *hash = total;
    return consumed == bytes;
}

inline unsigned int compact(Frame *frames, unsigned int count) {
    if (!count || count > SUSAMUNE_TAS_RAW_FRAMES) return 0;
    const unsigned int blocks = (count + kBlock - 1) / kBlock;
    // Shift past the index and enough mask bytes for the worst prefix expansion.
    const unsigned int shift = kIndex + blocks * 4u;
    const unsigned int raw = count * sizeof(Frame);
    if (raw + shift > kBytes) return 0;
    unsigned int used = shift + 4 * count;
    for (unsigned int i = 0; i < count; ++i)
        if (!(i % kBlock) || !sameInput(&frames[i].input, &frames[i - 1].input)) used += kInput;
    const unsigned int extra = SUSAMUNE_TAS_RAW_FRAMES - count + kBlock;
    // Preserve the old capacity even if every subsequent input changes.
    if (used + extra * sizeof(Frame) + 4u * ((extra + kBlock - 1) / kBlock + 1u) > kBytes) return 0;

    auto *tape = reinterpret_cast<unsigned char *>(frames);
    __builtin_memmove(tape + shift, tape, raw);
    __builtin_memset(tape, 0, kIndex);
    used = kIndex;
    for (unsigned int i = 0; i < count; ++i) {
        Frame frame;
        __builtin_memcpy(&frame, tape + shift + i * sizeof(Frame), sizeof(frame));
        if (!append(tape, i, used, frame)) __builtin_trap();
    }
    return used;
}

} // namespace TasTape

#endif

