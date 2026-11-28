#ifndef SUSAMUNE_ILING_EPISODES_H
#define SUSAMUNE_ILING_EPISODES_H

// Append only: each choice belongs to the IL's stable PB slot.
#define SUSAMUNE_IL_EPISODE_LIST(X) \
    X(100, "bianco_100") \
    X(101, "ricco_100") \
    X(102, "gelato_100") \
    X(103, "pinna_100") \
    X(104, "sirena_100") \
    X(105, "noki_100") \
    X(106, "pianta_100") \
    X(29, "gelato_hidden") \
    X(59, "noki_hidden") \
    X(69, "pianta_hidden") \
    X(126, "bianco_3_full_reds") \
    X(127, "bianco_6_full_reds") \
    X(128, "ricco_4_full_reds") \
    X(129, "gelato_1_full_reds") \
    X(130, "pinna_2_full_reds") \
    X(131, "pinna_6_full_reds") \
    X(132, "sirena_2_full_reds") \
    X(133, "sirena_4_full_reds") \
    X(134, "noki_6_full_reds") \
    X(135, "pianta_5_full_reds") \
    X(112, "gelato_enter_plaza") \
    X(84, "pianta_enter_plaza") \
    X(108, "ricco_enter_plaza") \
    X(109, "bianco_enter_plaza") \
    X(120, "sirena_enter_plaza") \
    X(110, "noki_enter_plaza") \
    X(111, "corona_enter_plaza") \
    X(113, "pinna_enter_plaza")

#define SUSAMUNE_IL_EPISODE_MAGIC 0x53494550u
#define SUSAMUNE_IL_EPISODE_VERSION 1u
#define SUSAMUNE_IL_ONLINE_EPISODE_COUNT 21u
#define SUSAMUNE_IL_EPISODE_COUNT 28u
#define SUSAMUNE_IL_START_COUNT 34u
#define SUSAMUNE_IL_START_BYTES (SUSAMUNE_IL_START_COUNT / 2u)
#define SUSAMUNE_CFG_FLAG_IL_EPISODES 0x00400000u
struct SusamuneILEpisodesCfg {
    unsigned int magic;
    unsigned short version;
    unsigned short count;
    // 0 keeps the catalogue default; 1..8 selects a numbered episode.
    unsigned char episodes[SUSAMUNE_IL_EPISODE_COUNT];
    unsigned char starts[SUSAMUNE_IL_START_BYTES];
    unsigned char reserved[11];
};
// Stable IL IDs in persistence order. Two start choices fit in each byte.
static inline unsigned int SusamuneILStartEntry(unsigned int index)
{
    static const unsigned char entries[SUSAMUNE_IL_START_COUNT] = {
        38, 42, 44, 45, 46, 47, 48, 49, 50, 51, 127,
        52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 128, 129,
        114, 116, 117, 118, 119, 120, 132, 133
    };
    return index < SUSAMUNE_IL_START_COUNT ? entries[index] : 255u;
}
static inline int SusamuneILStartIndex(unsigned int entry)
{
    unsigned int index;
    for (index = 0; index < SUSAMUNE_IL_START_COUNT; ++index)
        if (SusamuneILStartEntry(index) == entry) return (int)index;
    return -1;
}
static inline unsigned int SusamuneILStartValue(const volatile unsigned char *choices,
                                               unsigned int index)
{
    return (choices[index / 2u] >> ((index & 1u) * 4u)) & 15u;
}
static inline void SusamuneSetILStartValue(volatile unsigned char *choices,
                                          unsigned int index, unsigned int value)
{
    const unsigned int shift = (index & 1u) * 4u;
    choices[index / 2u] = (unsigned char)
        ((choices[index / 2u] & ~(15u << shift)) | (value << shift));
}
#define SUSAMUNE_IL_EPISODES_CFG_OFFSET 0x1940u
#define SUSAMUNE_IL_EPISODES_PHYS_PTR \
    ((struct SusamuneILEpisodesCfg *)(SUSAMUNE_MEM2_CFG_PHYS_BASE + SUSAMUNE_IL_EPISODES_CFG_OFFSET))
#if defined(IS_EMULATOR) && IS_EMULATOR
#define SUSAMUNE_IL_EPISODES_LIVE_PTR ((struct SusamuneILEpisodesCfg *)0x71900060u)
#else
#define SUSAMUNE_IL_EPISODES_LIVE_PTR \
    ((struct SusamuneILEpisodesCfg *)(SUSAMUNE_MEM2_CFG_PPC_BASE + SUSAMUNE_IL_EPISODES_CFG_OFFSET))
#endif
typedef char susamune_il_episodes_size_check[(sizeof(struct SusamuneILEpisodesCfg) == 64) ? 1 : -1];

#endif
