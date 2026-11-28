// Dolphin has no ARM split-statistics mailbox. Use that existing reserved span.
constexpr u32 kDolphinPlaylistGenerationSize = 0x4000u;
constexpr u32 kDolphinPlaylistSplitCount = 2u * SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT;
constexpr char kDolphinPlaylistFile[] = "ms_playlists";

struct DolphinPlaylistImage {
    u32 magic, generation, checksum;
    SusamuneStagePlaylistsCfg cfg;
    SusamunePlaylistLabels labels;
    SusamunePlaylistSplits splits[kDolphinPlaylistSplitCount];
};

enum DolphinPlaylistPhase : u8 { PLAYLIST_BOOT_A, PLAYLIST_BOOT_B, PLAYLIST_IDLE, PLAYLIST_CREATE, PLAYLIST_WRITE };
struct DolphinPlaylistStorage {
    DolphinPlaylistImage live, read;
    u32 ticket;
    DolphinPlaylistPhase phase;
    u8 generationSlot;
    bool found, exists, unsafe, unknown;
};

static_assert(sizeof(DolphinPlaylistImage) <= kDolphinPlaylistGenerationSize, "Dolphin playlist card generation too small");
static_assert(sizeof(DolphinPlaylistStorage) <= SUSAMUNE_PLAYLIST_EXTRA_OFFSET, "Dolphin playlist file work overlaps the current run");
#define sDolphinPlaylists (*reinterpret_cast<DolphinPlaylistStorage *>(SUSAMUNE_DOLPHIN_SPLIT_STATS_PPC_BASE))

u32 dolphinPlaylistChecksum(const DolphinPlaylistImage &image) {
    const u8 *data = reinterpret_cast<const u8 *>(&image.cfg);
    const u32 bytes = sizeof(image) - __builtin_offsetof(DolphinPlaylistImage, cfg);
    u32 hash = playlistHashWord(2166136261u, image.generation);
    for (u32 i = 0; i < bytes; ++i) hash = playlistHashWord(hash, data[i]);
    return hash;
}

bool validDolphinPlaylistImage(const DolphinPlaylistImage &image) {
    if (image.magic != SUSAMUNE_PLAYLIST_EXTRA_MAGIC ||
        !validPlaylistMailbox(&image.cfg) || image.checksum != dolphinPlaylistChecksum(image) ||
        image.labels.magic != SUSAMUNE_PLAYLIST_EXTRA_MAGIC)
        return false;
    const auto &cfg = image.cfg;
    for (u32 slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; ++slot) {
        const u8 count = cfg.counts[slot];
        const unsigned id = SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot;
        if (count > SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
            image.labels.names[slot][SUSAMUNE_PLAYLIST_NAME_BYTES - 1] ||
            cfg.contentHashes[id] != playlistContentHash(id, cfg.revisions[slot], count,
                                                         cfg.entries[slot], cfg.actions[slot]))
            return false;
        for (unsigned i = 0; i < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; ++i) {
            const u8 entry = cfg.entries[slot][i];
            const bool action = actionAt(cfg.actions[slot], i);
            if (i >= count ? entry || action : entry >= ILing::count() ||
                (action && entry != SUSAMUNE_STAGE_PLAYLIST_ACTION_BIANCO_1 &&
                 entry != SUSAMUNE_STAGE_PLAYLIST_ACTION_GELATO_1 &&
                 entry != SUSAMUNE_STAGE_PLAYLIST_ACTION_PIANTA_5)) return false;
        }
    }
    return true;
}

void finishDolphinPlaylistInit() {
    auto &disk = sDolphinPlaylists;
    disk.phase = PLAYLIST_IDLE;
    if (disk.unsafe || (disk.unknown && !disk.found)) return;
    if (!disk.found) {
        memset(&disk.live, 0, sizeof(disk.live));
        auto &cfg = disk.live.cfg;
        cfg.magic = SUSAMUNE_STAGE_PLAYLIST_MAGIC;
        cfg.version = SUSAMUNE_STAGE_PLAYLIST_VERSION;
        cfg.slotCount = SUSAMUNE_STAGE_PLAYLIST_COUNT;
        cfg.capacity = SUSAMUNE_STAGE_PLAYLIST_CAPACITY;
        cfg.builtinCount = SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT;
        cfg.regionCount = SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT;
        cfg.actionBytes = SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES;
        cfg.actionSchema = SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA;
        for (u32 i = 0; i < SUSAMUNE_STAGE_PLAYLIST_COUNT; ++i) {
            const u32 id = i + SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT;
            cfg.contentHashes[id] = playlistContentHash(id, 0, 0, cfg.entries[i], cfg.actions[i]);
        }
        memset(cfg.bestQf, 0xff, sizeof(cfg.bestQf));
        disk.live.labels.magic = SUSAMUNE_PLAYLIST_EXTRA_MAGIC;
    }
    sPlaylist.mailbox.labels = disk.live.labels;
    sPlaylist.extras = sPlaylistsAvailable = true;
    reconcileBuiltinHashes(&disk.live.cfg);
}

bool publishDolphinPlaylist(PlaylistSaveKind kind) {
    auto &disk = sDolphinPlaylists;
    auto &extra = sPlaylist.mailbox;
    const u32 slot = extra.index % kDolphinPlaylistSplitCount;
    if (kind == PLAYLIST_SAVE_READ) {
        extra.splits = disk.live.splits[slot];
        acceptPlaylistSplits();
        return true;
    }
    if (kind == PLAYLIST_SAVE_BEST && extra.operation == SUSAMUNE_PLAYLIST_EXTRA_BEST)
        disk.live.splits[slot] = extra.splits;
    disk.live.magic = SUSAMUNE_PLAYLIST_EXTRA_MAGIC;
    disk.live.generation++;
    disk.live.labels = extra.labels;
    disk.live.checksum = dolphinPlaylistChecksum(disk.live);
    disk.phase = disk.exists ? PLAYLIST_WRITE : PLAYLIST_CREATE;
    sPlaylistSavePending = true;
    sPlaylistSaveKind = (u8)kind;
    sPlaylistLastError = 0;
    return true;
}

void pollDolphinPlaylists() {
    auto &disk = sDolphinPlaylists;
    const auto phase = disk.phase;
    if (phase == PLAYLIST_IDLE || !DolphinFiles::available()) return;
    if (!disk.ticket) {
        if (phase <= PLAYLIST_BOOT_B) {
            const u32 offset = phase == PLAYLIST_BOOT_B ? kDolphinPlaylistGenerationSize : 0;
            disk.ticket = DolphinFiles::read(kDolphinPlaylistFile, &disk.read, sizeof(disk.read), offset);
        } else if (phase == PLAYLIST_CREATE) {
            disk.ticket = DolphinFiles::create(kDolphinPlaylistFile, 2 * kDolphinPlaylistGenerationSize);
        } else {
            disk.ticket = DolphinFiles::write(kDolphinPlaylistFile, &disk.live, sizeof(disk.live),
                                              (disk.generationSlot ^ 1u) * kDolphinPlaylistGenerationSize);
        }
        return;
    }
    DolphinFiles::Result result;
    if (!DolphinFiles::take(disk.ticket, &result)) return;
    disk.ticket = 0;
    if (phase <= PLAYLIST_BOOT_B) {
        if (result.error == CARD_ERROR_NOFILE && phase == PLAYLIST_BOOT_A) {
            finishDolphinPlaylistInit();
            return;
        }
        if (result.error || result.bytes != sizeof(disk.read))
            disk.unsafe = true;
        else {
            disk.exists = true;
            if (validDolphinPlaylistImage(disk.read) &&
                (!disk.found || (s32)(disk.read.generation - disk.live.generation) > 0)) {
                disk.live = disk.read;
                disk.generationSlot = phase == PLAYLIST_BOOT_B;
                disk.found = true;
            } else if (disk.read.magic != 0 && disk.read.magic != 0xffffffffu &&
                       disk.read.magic != SUSAMUNE_PLAYLIST_EXTRA_MAGIC) {
                disk.unknown = true;
            }
        }
        if (phase == PLAYLIST_BOOT_A) disk.phase = PLAYLIST_BOOT_B;
        else finishDolphinPlaylistInit();
        return;
    }
    if (phase == PLAYLIST_CREATE && !result.error) {
        disk.exists = true;
        disk.phase = PLAYLIST_WRITE;
        return;
    }
    disk.phase = PLAYLIST_IDLE;
    sPlaylistSavePending = false;
    sPlaylistLastError = result.error;
    if (!result.error && result.bytes == sizeof(disk.live)) {
        disk.generationSlot ^= 1u;
        if (gMenu) gMenu->toast(sPlaylistSaveKind == PLAYLIST_SAVE_BEST ?
                               "Playlist best saved" : "Playlist saved");
    } else {
        sPlaylistsAvailable = false;
        if (sRuntime.draftPlaylistId == sPlaylistPendingDraftId &&
            sRuntime.draftPlaylistHash == sPlaylistPendingDraftHash)
            invalidateDraftIdentity();
        if (gMenu) gMenu->toast("Playlist storage unavailable");
    }
    sPlaylistSaveKind = PLAYLIST_SAVE_NONE;
    sPlaylistPendingDraftId = kInvalidPlaylistId;
    sPlaylistPendingDraftHash = 0;
}
