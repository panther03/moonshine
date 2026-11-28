#ifndef SUSAMUNE_STAGE_PLAYLIST_EXTRA_H
#define SUSAMUNE_STAGE_PLAYLIST_EXTRA_H

#include "susamune/susamune_cfg.h"

#define SUSAMUNE_PLAYLIST_NAME_BYTES 16u
#define SUSAMUNE_PLAYLIST_EXTRA_FLAG 0x2u
#define SUSAMUNE_PLAYLIST_EXTRA_MAGIC 0x53504c33u
#define SUSAMUNE_PLAYLIST_SPLIT_RECORDS \
    (2u * SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT * SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT)

enum SusamunePlaylistExtraOp {
    SUSAMUNE_PLAYLIST_EXTRA_SAVE,
    SUSAMUNE_PLAYLIST_EXTRA_READ,
    SUSAMUNE_PLAYLIST_EXTRA_BEST,
};

struct SusamunePlaylistLabels {
    unsigned int magic, checksum;
    char names[SUSAMUNE_STAGE_PLAYLIST_COUNT][SUSAMUNE_PLAYLIST_NAME_BYTES];
};

struct SusamunePlaylistSplits {
    unsigned int key, count, checksum;
    unsigned int qf[SUSAMUNE_STAGE_PLAYLIST_CAPACITY];
};

struct SusamunePlaylistExtra {
    unsigned int operation, index, key, count;
    struct SusamunePlaylistLabels labels;
    struct SusamunePlaylistSplits splits;
    unsigned char pad[12];
};

#define SUSAMUNE_PLAYLIST_EXTRA_OFFSET 0xA600u
#define SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR \
    ((struct SusamunePlaylistExtra *)(SUSAMUNE_CONSOLE_SPLIT_STATS_PHYS_BASE + SUSAMUNE_PLAYLIST_EXTRA_OFFSET))
#define SUSAMUNE_PLAYLIST_EXTRA_PPC_BASE \
    (SUSAMUNE_CONSOLE_SPLIT_STATS_PPC_BASE + SUSAMUNE_PLAYLIST_EXTRA_OFFSET)
#define SUSAMUNE_PLAYLIST_SPLIT_FILE_OFFSET \
    (sizeof(struct SusamuneStagePlaylistsFile) + sizeof(struct SusamunePlaylistLabels))
#define SUSAMUNE_PLAYLIST_V3_FILE_SIZE \
    (SUSAMUNE_PLAYLIST_SPLIT_FILE_OFFSET + \
     SUSAMUNE_PLAYLIST_SPLIT_RECORDS * sizeof(struct SusamunePlaylistSplits))

typedef char stage_playlist_extra_gap_check[
    (sizeof(struct SusamuneSplitStatsCfg) <= SUSAMUNE_PLAYLIST_EXTRA_OFFSET &&
     SUSAMUNE_PLAYLIST_EXTRA_OFFSET + 0x800u <= SUSAMUNE_SPLIT_STATS_MAILBOX_SIZE &&
     sizeof(struct SusamunePlaylistExtra) % 32u == 0 &&
     sizeof(struct SusamunePlaylistExtra) + 2u * sizeof(struct SusamunePlaylistSplits) <= 0x800u) ? 1 : -1];

static inline unsigned int SusamunePlaylistSplitChecksum(const struct SusamunePlaylistSplits *split)
{
    unsigned int i, hash = (2166136261u ^ split->key) * 16777619u;
    hash = (hash ^ split->count) * 16777619u;
    for (i = 0; i < split->count; ++i)
        hash = (hash ^ split->qf[i]) * 16777619u;
    return hash;
}

static inline int SusamunePlaylistSplitsValid(const struct SusamunePlaylistSplits *split,
                                            unsigned int key, unsigned int count)
{
    unsigned int i, qf = 0;
    if (!key || !count || count > SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
        split->key != key || split->count != count ||
        split->checksum != SusamunePlaylistSplitChecksum(split))
        return 0;
    for (i = 0; i < count; ++i) {
        if (!split->qf[i] || split->qf[i] < qf || split->qf[i] == SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET)
            return 0;
        qf = split->qf[i];
    }
    return 1;
}

#endif
