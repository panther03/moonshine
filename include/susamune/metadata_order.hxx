#pragma once

namespace MetadataOrder {
constexpr unsigned Count = 19;
inline void reset(unsigned char *order) {
    for (unsigned i = 0; i < Count; ++i) order[i] = i;
}

inline unsigned digitBits(unsigned remaining) {
    return remaining <= 2 ? 1 : remaining <= 4 ? 2 :
           remaining <= 8 ? 3 : remaining <= 16 ? 4 : 5;
}

// The ranks in the remaining fields use exactly 64 bits. Zero is the old order.
inline void store(const unsigned char *order, volatile unsigned char *bytes) {
    unsigned long long packed = 0;
    unsigned used = 0;
    for (unsigned i = 0; i + 1 < Count; ++i) {
        const unsigned field = order[i];
        unsigned rank = 0;
        for (unsigned f = 0; f < field; ++f) rank += !(used & (1u << f));
        packed = (packed << digitBits(Count - i)) | rank;
        used |= 1u << field;
    }
    for (unsigned i = 8; i; --i) {
        bytes[i - 1] = static_cast<unsigned char>(packed);
        packed >>= 8;
    }
}

inline void load(unsigned char *order, const volatile unsigned char *bytes) {
    unsigned long long packed = 0;
    for (unsigned i = 0; i < 8; ++i) packed = (packed << 8) | bytes[i];
    unsigned char rank[Count] = {};
    for (unsigned remaining = 2; remaining <= Count; ++remaining) {
        const unsigned bits = digitBits(remaining);
        const unsigned digit = packed & ((1u << bits) - 1);
        if (digit >= remaining) { reset(order); return; }
        rank[Count - remaining] = digit;
        packed >>= bits;
    }
    unsigned used = 0;
    for (unsigned i = 0; i < Count; ++i) {
        unsigned digit = rank[i];
        for (unsigned field = 0; field < Count; ++field) {
            if (used & (1u << field)) continue;
            if (digit) { --digit; continue; }
            order[i] = field;
            used |= 1u << field;
            break;
        }
    }
}
}
