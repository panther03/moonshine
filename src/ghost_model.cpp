#include "susamune/ghost_model.hxx"
#include "susamune/live_race.hxx"

#include "Dolphin/GX.h"
#include "Dolphin/MTX.h"
#include "Dolphin/OS.h"
#include "Dolphin/mem.h"
#include "Dolphin/string.h"
#include "JSystem/J3D/J3DDrawBuffer.hxx"
#include "JSystem/J3D/J3DModel.hxx"
#include "JSystem/J3D/J3DModelLoaderDataBase.hxx"
#include "JSystem/J3D/J3DShape.hxx"
#include "JSystem/JDrama/JDRViewObjPtrListT.hxx"
#include "JSystem/JKernel/JKRFileLoader.hxx"
#include "JSystem/JKernel/JKRHeap.hxx"
#include "SMS/Player/Mario.hxx"
#include "SMS/Map/Map.hxx"
#include "SMS/Camera/CubeManagerBase.hxx"
#include "SMS/Player/MarioDraw.hxx"
#include "SMS/Player/Yoshi.hxx"
#include "SMS/Player/Watergun.hxx"
#include "Dolphin/math.h"
#include "SMS/MoveBG/ResetFruit.hxx"
#include "SMS/MarioUtil/ShadowUtil.hxx"
#include "SMS/Strategic/LiveActor.hxx"
#include "SMS/Strategic/ObjHitCheck.hxx"
#include "SMS/Strategic/Strategy.hxx"
#include "SMS/System/MarDirector.hxx"
#include "susamune/addresses.hxx"
#include "susamune/checksum.hxx"
#include "susamune/ghost.hxx"
#include "susamune/ghost_comparison_native.hxx"
#include "susamune/ghost_fludd.hxx"
#include "susamune/ghost_mario_model.hxx"
#include "susamune/ghost_model_asset.h"
#include "susamune/mod_bin.h"
#include "susamune/state_codec.hxx"
#include "susamune/ghost_storage.h"
#include "susamune/menu.hxx"
#include "susamune/settings.hxx"
#include "susamune/mario_colors.hxx"
#include "susamune/mario_color_texture.hxx"
#include "susamune/model_color_draw.hxx"
#include "susamune/live_colours.hxx"

class TScreenTexture {
public:
    bool replace(J3DModelData *, const char *);
};

extern TScreenTexture *gpScreenTexture;
extern "C" u8 nozzleBmdData[6][0x1c];
extern "C" f32 ghostSquareRoot(f32) asm("sqrtf__3stdFf");
extern "C" void ghostFluddTransform(const void *, f32, u16, J3DTransformInfo *)
    asm("calcTransform__18J3DAnmTransformKeyCFfUsP16J3DTransformInfo");

// Retail lighting routes: the light manager owns the buffers and installs the
// matching environment lights when they are drawn, after model submission.
extern "C" void *gpLightManager;
extern "C" u8 j3dSys[];
extern "C" Mtx ghostCurrentMatrix asm("mCurrentMtx__6J3DSys");
extern "C" void ghostLightEntry(void *, int)
    asm("changeLightDrawBuffer__15TLightWithDBSetFi");
extern "C" void ghostLightExit(void *)
    asm("resetLightDrawBuffer__15TLightWithDBSetFv");
extern "C" u32 ghostMaterialPacketVtable[] asm("__vt__12J3DMatPacket");

J3DMtxCalc *J3DNewMtxCalcAnm(u32, J3DAnmTransform *);

namespace GhostModel {
namespace {

enum Appearance {
    APPEARANCE_SHADOW = 0,
    APPEARANCE_PIANTA = 1,
    APPEARANCE_MARIO = 2,
    MODEL_SLOT_COUNT = 3,
};

struct AssetHeader {
    u32 magic;
    u16 version;
    u16 headerSize;
    s32 status;
    u32 totalSize;
    u32 bmdOffset;
    u32 bmdSize;
    u32 payloadChecksum;
    u32 reserved;
};

struct ModelSlot {
    JKRExpHeap *heap;
    J3DModelData *data;
    J3DModel *model;
    J3DMtxCalc *mtxCalc;
    J3DMtxCalc *upperCalc;
    bool opaque;
    bool opacityConfigured;
    bool colorCallbacksInstalled;
};

enum AttachmentKind {
    ATTACHMENT_NONE,
    ATTACHMENT_YOSHI,
    ATTACHMENT_HELD,
    ATTACHMENT_FLUDD,
    ATTACHMENT_NOZZLE,
};

struct AttachmentPacketState {
    GXColor channelColor;
    GXColorS10 tevColor;
    bool tintTevColor;
};

struct AttachmentModel {
    J3DModelData *data;
    J3DModelData *sourceData;
    J3DModel *model;
    int runner;
    AttachmentKind kind;
    AttachmentPacketState packetState;
    u32 estimatedBytes;
    u32 usedBytes;
};

struct AttachmentRequest {
    AttachmentKind kind;
    J3DModel *source;
};

const u32 kCueCalcView = 0x00000004u;
const u32 kCueEntry = 0x00000200u;
const u32 kRegistrationMinFree = 64u;
const u32 kShadowLoadFlags = 0x10210000u;
const u32 kPiantaLoadFlags = 0x10040000u;
const u32 kShadowWorstCaseUsed = 0x118CDu;
const u32 kPiantaWorstCaseUsed = 0x11B4Du;
#if IS_EMULATOR
const u32 kPrimaryHeapBase = SUSAMUNE_DOLPHIN_GHOST_MODEL_PPC_BASE;
const u32 kSecondaryHeapBase = kPrimaryHeapBase + SUSAMUNE_GHOST_MODEL_HEAP_SIZE;
const u32 kShadowResourceBase = kSecondaryHeapBase + SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE;
const u32 kPiantaResourceBase = kShadowResourceBase + SUSAMUNE_GHOST_SHADOW_BMD_SIZE;
static_assert(kPiantaResourceBase + SUSAMUNE_GHOST_PIANTA_BMD_SIZE <=
              SUSAMUNE_DOLPHIN_GHOST_MODEL_PPC_BASE + SUSAMUNE_DOLPHIN_GHOST_MODEL_SPAN &&
              SUSAMUNE_GHOST_SHADOW_ASSET_BUFFER_SIZE <= SUSAMUNE_GHOST_MODEL_HEAP_SIZE &&
              SUSAMUNE_GHOST_PIANTA_ASSET_BUFFER_SIZE <= SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE,
              "Dolphin ghost assets exceed their existing model windows");

bool prepareDolphinModelMemory() {
    if (*reinterpret_cast<volatile u32 *>(0x80000028u) != 0x02000000u ||
        *reinterpret_cast<volatile u32 *>(0x800000F0u) != 0x01800000u ||
        !JKRHeap::sRootHeap || reinterpret_cast<u32>(JKRHeap::sRootHeap->mEnd) > kPrimaryHeapBase)
        return false;
    const auto interrupts = OSDisableInterrupts();
    u32 upper, lower;
    __asm__ volatile("mfspr %0,540\n mfspr %1,541" : "=r"(upper), "=r"(lower));
    const bool valid = lower == 0x01000002u &&
        (upper == 0x810000FFu || upper == 0x810001FFu);
    if (valid) {
        // Retail maps only 24 MiB. Extend the data BAT; leave the game arena alone.
        const u32 extended = 0x810001FFu;
        __asm__ volatile("sync\n mtspr 540,%0\n isync" :: "r"(extended) : "memory");
    }
    OSRestoreInterrupts(interrupts);
    return valid;
}
#else
const u32 kPrimaryHeapBase = SUSAMUNE_GHOST_MODEL_HEAP_PPC_BASE;
const u32 kSecondaryHeapBase = SUSAMUNE_GHOST_SECONDARY_HEAP_PPC_BASE;
#endif
const u32 kModelAllocationPreflight = 0x12000u;
const u32 kFixedExpHeapOverhead = 0x130u;
const u32 kAttachmentInstanceMax = 0xFF00u;
const u32 kAttachmentAllocOverhead = 0x40u;
const u32 kShapePacketStride = 0x34u;
const u32 kMaterialPacketStride = 0x48u;
const u32 kDisplayListObjectSize = 0x10u;
const u32 kVertexBufferSize = 0x3Cu;
const u32 kShapePacketUserAreaOffset = 0x0Cu;
const u32 kShapePacketCallbackOffset = 0x10u;
const u32 kShapePacketShapeOffset = 0x14u;
const u32 kShapePacketDrawMtxOffset = 0x18u;
const u32 kShapePacketNrmMtxOffset = 0x1Cu;
const u32 kShapePacketViewNoOffset = 0x20u;
const u32 kExpectedJointCount = 29u;
const u16 kYoshiMaxJointCount = 38u;
const u16 kYoshiMaxEnvelopeCount = 52u;
const u16 kYoshiMaxDrawMtxCount = 126u;
const u16 kYoshiMaxShapeCount = 11u;
const u16 kYoshiMaxMaterialCount = 11u;
const f32 kAngleToRadians = 0.00009587379924285257f;
// Mario's BCK table is 0..198; retail indexes rider poses 0xB6..0xC6 directly.
const u16 kMarioBckCount = 199u;
const u32 kJumpBaseObjectId = 0x40000017u;
const u32 kRedPepperObjectId = 0x40000395u;
const char kShadowModelPath[] = "/scene/kagemario/default.bmd";
const char kPiantaModelPath[] = "/scene/map/map/pad/monteman_model.bmd";
const char kShadowTextureName[] = "H_kagemario_dummy";

static_assert(sizeof(AssetHeader) == SUSAMUNE_GHOST_MODEL_ASSET_HEADER_SIZE,
              "ghost model asset header ABI changed");
static_assert(SUSAMUNE_GHOST_MODEL_HEAP_OFFSET ==
                  SUSAMUNE_GHOST_MAX_SAMPLE_DATA_SIZE,
              "primary model heap must follow the sample payload");
static_assert(SUSAMUNE_GHOST_MODEL_HEAP_OFFSET +
                      SUSAMUNE_GHOST_MODEL_HEAP_SIZE <=
                  SUSAMUNE_GHOST_SEGMENT_TABLE_OFFSET,
              "primary model heap overlaps playback data");
static_assert(SUSAMUNE_GHOST_MAX_FILE_SIZE <=
                  SUSAMUNE_GHOST_FILE_TRANSFER_SIZE,
              "ghost file exceeds the separate transfer allocation");
static_assert(SUSAMUNE_GHOST_SECONDARY_HEAP_OFFSET +
                      SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE ==
                  SUSAMUNE_GHOST_SLOT_SIZE,
              "secondary model heap must consume the transfer tail");
static_assert((SUSAMUNE_GHOST_FILE_TRANSFER_PPC_BASE & 31u) == 0,
              "transfer bank must be cache-line aligned");
static_assert(kShadowWorstCaseUsed <= kModelAllocationPreflight,
              "Shadow allocation proof exceeds the preflight bound");
static_assert(kPiantaWorstCaseUsed <= kModelAllocationPreflight,
              "Piantissimo allocation proof exceeds the preflight bound");
static_assert(SUSAMUNE_GHOST_MODEL_HEAP_SIZE >=
                  kModelAllocationPreflight + kFixedExpHeapOverhead,
              "primary model heap cannot satisfy its preflight");
static_assert(SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE >=
                  kModelAllocationPreflight + kFixedExpHeapOverhead,
              "secondary model heap cannot satisfy its preflight");
static_assert(SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE >=
                  GhostMarioModel::kAllocationPreflight + kFixedExpHeapOverhead,
              "Mario must fit the existing secondary heap");
static_assert(SUSAMUNE_MOD_ATTACHMENT_HEAP_SIZE >=
                  kAttachmentInstanceMax * 2u + kFixedExpHeapOverhead,
              "attachment heap cannot hold two worst-case instances");
static_assert(SUSAMUNE_MOD_ATTACHMENT_HEAP_OFFSET ==
                  SUSAMUNE_MOD_MEM1_WORKING_CAP_SIZE,
              "attachment heap must follow the mod working cap");
static_assert(SUSAMUNE_MOD_ATTACHMENT_HEAP_OFFSET +
                      SUSAMUNE_MOD_ATTACHMENT_HEAP_SIZE <=
                  SUSAMUNE_MOD_SCRATCH_OFFSET,
              "attachment heap overlaps mod scratch");
static_assert(SUSAMUNE_GHOST_MAX_SAMPLE_DATA_SIZE +
                      SUSAMUNE_GHOST_SHADOW_ASSET_BUFFER_SIZE <=
                  SUSAMUNE_GHOST_SEGMENT_TABLE_OFFSET,
              "Shadow work copy overlaps the record segment table");

ModelSlot sSlots[MODEL_SLOT_COUNT];
struct ColourState {
    u8 *atlas;
    const ResTIMG *source;
    LiveColours::Palette palette;
    GXTexObj original, custom;
    bool ready;
};
ColourState sColours[MODEL_SLOT_COUNT];
Appearance sLoadedAlternative = APPEARANCE_PIANTA;
JKRExpHeap *sAttachmentHeap;
const int kAttachments = 9; // held/Yoshi, body, nozzle for each runner
AttachmentModel sAttachmentModels[kAttachments];
bool sRegistered;
bool sRefreshPlayer;
bool sPrepared[3];
AttachmentModel *sPreparedAttachments[kAttachments];
bool sSubmitted[3];
Ghost::VisualState sVisualStates[3];
bool sHaveVisualState[3];
bool sLoadedGroup;
int sLoadedOnlineModel = -1;
GXColor sGhostColor = {255, 255, 255, 160};
TMarDirector *volatile sPendingDirector;
volatile u32 sPendingGeneration;
u32 sQuiescedGeneration;
u32 sLoadedGeneration;

u32 readBig32(const u8 *bytes) {
    return (static_cast<u32>(bytes[0]) << 24) |
           (static_cast<u32>(bytes[1]) << 16) |
           (static_cast<u32>(bytes[2]) << 8) |
           static_cast<u32>(bytes[3]);
}

bool validBmdHeader(const void *resource, u32 size) {
    const u8 *bytes = static_cast<const u8 *>(resource);
    return bytes && memcmp(bytes, "J3D2bmd3", 8) == 0 &&
           readBig32(bytes + 8) == size;
}

bool validBmd(const void *resource, u32 size, u32 checksum) {
    return validBmdHeader(resource, size) &&
           Checksum::crc32(resource, size) == checksum;
}

const u8 *validateMaster(void *raw, u32 bufferSize, u32 magic,
                         u32 totalSize, u32 bmdOffset, u32 bmdSize,
                         u32 payloadChecksum) {
    DCInvalidateRange(raw, bufferSize);
    const AssetHeader *header = static_cast<const AssetHeader *>(raw);
    if (header->magic != magic ||
        header->version != SUSAMUNE_GHOST_MODEL_ASSET_VERSION ||
        header->headerSize != SUSAMUNE_GHOST_MODEL_ASSET_HEADER_SIZE ||
        header->status != SUSAMUNE_GHOST_MODEL_STATUS_READY ||
        header->totalSize != totalSize || header->bmdOffset != bmdOffset ||
        header->bmdSize != bmdSize ||
        header->payloadChecksum != payloadChecksum || header->reserved != 0 ||
        totalSize < bmdOffset || totalSize > bufferSize) {
        return nullptr;
    }
    const u8 *payload = static_cast<const u8 *>(raw) + bmdOffset;
    return Checksum::crc32(payload, totalSize - bmdOffset) == payloadChecksum
        ? payload
        : nullptr;
}

const u8 *shadowMaster() {
    void *asset = const_cast<SusamuneGhostShadowAsset *>(
        SUSAMUNE_GHOST_SHADOW_MASTER_PPC_PTR);
    return validateMaster(asset, SUSAMUNE_GHOST_SHADOW_MASTER_SIZE,
                          SUSAMUNE_GHOST_SHADOW_ASSET_MAGIC,
                          SUSAMUNE_GHOST_SHADOW_ASSET_SIZE,
                          SUSAMUNE_GHOST_SHADOW_BMD_OFFSET,
                          SUSAMUNE_GHOST_SHADOW_BMD_SIZE,
                          SUSAMUNE_GHOST_SHADOW_PAYLOAD_CRC32);
}

const u8 *piantaMaster() {
    void *asset = const_cast<SusamuneGhostPiantaAsset *>(
        SUSAMUNE_GHOST_PIANTA_MASTER_PPC_PTR);
    return validateMaster(asset, SUSAMUNE_GHOST_PIANTA_MASTER_SIZE,
                          SUSAMUNE_GHOST_PIANTA_ASSET_MAGIC,
                          SUSAMUNE_GHOST_PIANTA_ASSET_SIZE,
                          SUSAMUNE_GHOST_PIANTA_BMD_OFFSET,
                          SUSAMUNE_GHOST_PIANTA_BMD_SIZE,
                          SUSAMUNE_GHOST_PIANTA_PAYLOAD_CRC32);
}

const void *stageLocalBmd(const char *path, u32 size, u32 checksum,
                          bool allowTextureMutation) {
    const void *resource = JKRFileLoader::getGlbResource(path);
    if (!validBmdHeader(resource, size)) return nullptr;
    return allowTextureMutation || Checksum::crc32(resource, size) == checksum
        ? resource
        : nullptr;
}

#if !IS_EMULATOR
const void *packedShadowResource() {
    auto *asset = reinterpret_cast<SusamuneGhostPackedShadowAsset *>(SUSAMUNE_GHOST_SHADOW_PACKED_MASTER_PPC_BASE);
    auto *working = reinterpret_cast<u8 *>(const_cast<SusamuneGhostShadowAsset *>(SUSAMUNE_GHOST_SHADOW_STAGING_PPC_PTR)) +
                    SUSAMUNE_GHOST_SHADOW_BMD_OFFSET;
    DCInvalidateRange(asset, sizeof(*asset));
    const auto &header = asset->header;
    if (header.magic != SUSAMUNE_GHOST_PACKED_SHADOW_MAGIC || header.version != 1 ||
        header.rawBytes != SUSAMUNE_GHOST_SHADOW_RAW_BYTES ||
        header.rawChecksum != SUSAMUNE_GHOST_SHADOW_PAYLOAD_CRC32 ||
        !header.packedBytes || header.packedBytes > sizeof(asset->payload) ||
        !StateCodec::decodeLz4Block(asset->payload, header.packedBytes, working, header.rawBytes) ||
        Checksum::crc32(working, header.rawBytes) != SUSAMUNE_GHOST_SHADOW_PAYLOAD_CRC32 ||
        !validBmdHeader(working, SUSAMUNE_GHOST_SHADOW_BMD_SIZE)) return nullptr;
    DCFlushRange(working, header.rawBytes);
    return working;
}
#endif

const void *shadowResource() {
#if !IS_EMULATOR
    if (SusamuneModV4CompactShadow(reinterpret_cast<const void *>(SUSAMUNE_MEM2_MODBIN_PPC_BASE))) {
        if (const void *working = packedShadowResource()) return working;
        return stageLocalBmd(kShadowModelPath, SUSAMUNE_GHOST_SHADOW_BMD_SIZE,
                             SUSAMUNE_GHOST_SHADOW_BMD_CRC32, true);
    }
#endif
    const u8 *master = shadowMaster();
    if (master) {
#if IS_EMULATOR
        u8 *working = reinterpret_cast<u8 *>(kShadowResourceBase);
#else
        SusamuneGhostShadowAsset *workingAsset =
            const_cast<SusamuneGhostShadowAsset *>(
                SUSAMUNE_GHOST_SHADOW_STAGING_PPC_PTR);
        u8 *working = reinterpret_cast<u8 *>(workingAsset) +
                      SUSAMUNE_GHOST_SHADOW_BMD_OFFSET;
#endif
        memcpy(working, master, SUSAMUNE_GHOST_SHADOW_BMD_SIZE);
        DCFlushRange(working, SUSAMUNE_GHOST_SHADOW_BMD_SIZE);
        if (!validBmd(working, SUSAMUNE_GHOST_SHADOW_BMD_SIZE,
                      SUSAMUNE_GHOST_SHADOW_BMD_CRC32)) {
            return nullptr;
        }
        return working;
    }
    const void *local = stageLocalBmd(
        kShadowModelPath, SUSAMUNE_GHOST_SHADOW_BMD_SIZE,
        SUSAMUNE_GHOST_SHADOW_BMD_CRC32, true);
    return local;
}

const void *piantaResource() {
    const u8 *master = piantaMaster();
    if (master && validBmd(master, SUSAMUNE_GHOST_PIANTA_BMD_SIZE,
                           SUSAMUNE_GHOST_PIANTA_BMD_CRC32)) {
#if IS_EMULATOR
        void *working = reinterpret_cast<void *>(kPiantaResourceBase);
        memcpy(working, master, SUSAMUNE_GHOST_PIANTA_BMD_SIZE);
        DCFlushRange(working, SUSAMUNE_GHOST_PIANTA_BMD_SIZE);
        return working;
#else
        return master;
#endif
    }
    const void *local = stageLocalBmd(
        kPiantaModelPath, SUSAMUNE_GHOST_PIANTA_BMD_SIZE,
        SUSAMUNE_GHOST_PIANTA_BMD_CRC32, false);
    return local;
}

u8 ghostAlpha() {
    static const u8 kOpacity[] = {64, 128, 192, 255};
    u8 choice = gSettings.get(SETTING_GHOST_OPACITY);
    if (choice >= sizeof(kOpacity)) choice = 1;
    return kOpacity[choice];
}

J3DAnmTransform *marioAnimation(u16 logicalId, bool ridingYoshi, bool upper = false) {
    if (!gpMarioOriginal || !gpMarioOriginal->mModelData ||
        !gpMarioOriginal->mModelData->_04 ||
        logicalId > SUSAMUNE_GHOST_ANIMATION_ID_MAX) {
        return nullptr;
    }
    // Retail bypasses gMarioAnimeData for 0xB6..0xC6 rider poses.
    const u16 bckId = ridingYoshi
        ? logicalId : upper ? gMarioAnimeData[logicalId].mAnimFluddID
                           : gMarioAnimeData[logicalId].mAnimID;
    if (bckId >= kMarioBckCount) return nullptr;
    u8 *common = static_cast<u8 *>(gpMarioOriginal->mModelData->_04);
    J3DAnmTransform **animations =
        *reinterpret_cast<J3DAnmTransform ***>(common + 4);
    return animations ? animations[bckId] : nullptr;
}

J3DAnmTransform **animationSlot(ModelSlot &slot) {
    return slot.mtxCalc
        ? reinterpret_cast<J3DAnmTransform **>(
              reinterpret_cast<u8 *>(slot.mtxCalc) - 0x10)
        : nullptr;
}

s16 animationFrameMax(const J3DAnmTransform *animation) {
    return animation
        ? *reinterpret_cast<const s16 *>(
              reinterpret_cast<const u8 *>(animation) + 2)
        : 0;
}

f32 *animationFrame(J3DAnmTransform *animation) {
    return animation
        ? reinterpret_cast<f32 *>(reinterpret_cast<u8 *>(animation) + 4)
        : nullptr;
}

J3DMtxCalc **rootMtxCalcSlot(ModelSlot &slot) {
    return slot.data && slot.data->mRootNode
        ? reinterpret_cast<J3DMtxCalc **>(
              reinterpret_cast<u8 *>(slot.data->mRootNode) + 0x58)
        : nullptr;
}

bool configureOpacity(ModelSlot &slot, bool opaque) {
    if (!slot.data || !slot.model) return false;
    if (slot.opacityConfigured && slot.opaque == opaque) return true;
    const u16 materialCount = slot.data->getMaterialNum();
    for (u16 i = 0; i < materialCount; ++i) {
        u8 *material = reinterpret_cast<u8 *>(slot.data->mMaterials[i]);
        if (!material) return false;
        u32 *mode = reinterpret_cast<u32 *>(material + 0x08);
        u8 *pe = *reinterpret_cast<u8 **>(material + 0x30);
        if (!pe) return false;

        *mode = (*mode & ~7u) | (opaque ? 1u : 4u);
        *reinterpret_cast<u16 *>(pe + 0x08) = 0x00E7u;
        pe[0x0a] = 0;
        pe[0x0b] = 0;
        pe[0x0c] = opaque ? GX_BM_NONE : GX_BM_BLEND;
        pe[0x0d] = opaque ? GX_BL_ONE : GX_BL_SRCALPHA;
        pe[0x0e] = opaque ? GX_BL_ZERO : GX_BL_INVSRCALPHA;
        pe[0x0f] = GX_LO_COPY;
        *reinterpret_cast<u16 *>(pe + 0x10) = opaque ? 0x0017u : 0x0016u;
    }
    slot.model->makeDL();
    slot.opaque = opaque;
    slot.opacityConfigured = true;
    return true;
}

void bodyPacketCallback(J3DShapePacket *packet, int stage) {
    if (stage == 0) {
        const GXColor *original = *reinterpret_cast<const GXColor **>(
            reinterpret_cast<u8 *>(packet) + kShapePacketUserAreaOffset);
        GXColor color = *original;
        color.a = sGhostColor.a;
        GXSetChanMatColor(GX_COLOR0A0, color);
    }
    static const u8 parts[] = {0, 0, 0, 0, 1, 8, 8, 16, 16, 6, 64};
    for (unsigned i = 0; i < MODEL_SLOT_COUNT; ++i) {
        ColourState &colours = sColours[i];
        const J3DModel *model = sSlots[i].model;
        if (!colours.ready || !model) continue;
        const u32 offset = reinterpret_cast<u32>(packet) - reinterpret_cast<u32>(model->mShapePackets);
        if (offset >= sizeof(parts) * kShapePacketStride || offset % kShapePacketStride ||
            !(parts[offset / kShapePacketStride] & colours.palette.mask)) continue;
        GXLoadTexObj(stage == 0 ? &colours.custom : &colours.original, GX_TEXMAP0);
        return;
    }
}

bool installColorCallbacks(ModelSlot &slot) {
    if (!slot.data || !slot.model) return false;
    if (slot.colorCallbacksInstalled) return true;
    // The retail helper writes complete XF RGBA regardless of GX_ALPHA0.
    // Keep each private material's native RGB and change only ghost opacity.
    for (u16 i = 0; i < slot.data->getMaterialNum(); ++i) {
        u8 *material = reinterpret_cast<u8 *>(slot.data->mMaterials[i]);
        const u8 *color = *reinterpret_cast<u8 **>(material + 0x20);
        J3DShape *shape = *reinterpret_cast<J3DShape **>(material + 0x04);
        u8 *packet = reinterpret_cast<u8 *>(slot.model->mShapePackets) +
            static_cast<u32>(shape->_4) * kShapePacketStride;
        *reinterpret_cast<const void **>(packet + kShapePacketUserAreaOffset) = color + 4;
        *reinterpret_cast<void (**)(J3DShapePacket *, int)>(packet + kShapePacketCallbackOffset) = bodyPacketCallback;
    }
    slot.colorCallbacksInstalled = true;
    return true;
}

u64 alignTo(u64 value, u32 alignment) {
    return (value + alignment - 1u) &
           ~static_cast<u64>(alignment - 1u);
}

bool validAttachmentSource(const J3DModel *source, u32 *estimateOut, bool body = false) {
    if (!source || !source->mModelData || !estimateOut ||
        source->mBumpMtxBuf[0] || source->mBumpMtxBuf[1]) {
        return false;
    }
    J3DModelData *data = source->mModelData;
    const u16 joints = data->getJointNum();
    const u16 materials = data->getMaterialNum();
    const u16 shapes = data->mShapeNum;
    if (joints == 0 || joints > kYoshiMaxJointCount ||
        data->_84 > kYoshiMaxEnvelopeCount ||
        data->mDrawMtxData.mEntryNum > kYoshiMaxDrawMtxCount ||
        shapes == 0 || shapes > (body ? 64 : kYoshiMaxShapeCount) ||
        materials == 0 || materials > (body ? 64 : kYoshiMaxMaterialCount) ||
        !data->mMaterials || !data->mShapes) {
        return false;
    }

    u64 payload = alignTo(sizeof(J3DModel), 32u);
    payload += alignTo(joints, 4u);
    if (data->_84) payload += alignTo(data->_84, 4u);
    payload += alignTo(static_cast<u64>(joints) * sizeof(Mtx), 4u);
    if (data->_84) {
        payload += alignTo(static_cast<u64>(data->_84) * sizeof(Mtx), 4u);
    }
    // mtxNum is one: four pointer arrays and four matrix arrays.
    payload += 4u * sizeof(void *);
    payload += 2u * alignTo(static_cast<u64>(
        data->mDrawMtxData.mEntryNum) * sizeof(Mtx), 32u);
    payload += 2u * alignTo(static_cast<u64>(
        data->mDrawMtxData.mEntryNum) * sizeof(Mtx33), 32u);
    payload += static_cast<u64>(shapes) * kShapePacketStride;
    payload += static_cast<u64>(materials) * kMaterialPacketStride;
    payload += static_cast<u64>(materials) * kDisplayListObjectSize;
    payload += kVertexBufferSize;
    for (u16 i = 0; i < materials; ++i) {
        if (!data->mMaterials[i]) return false;
        payload += alignTo(data->mMaterials[i]->countDLSize(), 32u) * 2u;
    }
    const u64 allocationCount = 14u + (data->_84 ? 2u : 0u) +
                                static_cast<u64>(materials) * 3u;
    const u64 estimate = payload +
                         allocationCount * kAttachmentAllocOverhead;
    if (estimate > kAttachmentInstanceMax) return false;
    *estimateOut = static_cast<u32>(estimate);
    return true;
}

void attachmentPacketCallback(J3DShapePacket *packet, int phase) {
    if (!packet || phase != 0) return;
    u8 *raw = reinterpret_cast<u8 *>(packet);
    AttachmentPacketState *state =
        *reinterpret_cast<AttachmentPacketState **>(
            raw + kShapePacketUserAreaOffset);
    if (!state) return;
    GXSetChanMatColor(GX_COLOR0A0, state->channelColor);
    if (state->tintTevColor)
        GXSetTevColorS10(GX_TEVREG2, state->tevColor);
    // Full ghost opacity must retain the material's own glass/water blend.
    if (state->channelColor.a == 255) return;
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA,
                  GX_LO_COPY);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
}

void installAttachmentCallbacks(AttachmentModel &attachment) {
    if (!attachment.model || !attachment.data) return;
    for (u16 i = 0; i < attachment.data->mShapeNum; ++i) {
        u8 *packet = reinterpret_cast<u8 *>(attachment.model->mShapePackets) +
                     static_cast<u32>(i) * kShapePacketStride;
        *reinterpret_cast<AttachmentPacketState **>(
            packet + kShapePacketUserAreaOffset) = &attachment.packetState;
        *reinterpret_cast<void (**)(J3DShapePacket *, int)>(
            packet + kShapePacketCallbackOffset) = attachmentPacketCallback;
    }
}

bool isSupportedFruit(u32 objectId) {
    static_assert(TResetFruit::COCONUT == 0x40000390u,
                  "retail fruit id changed");
    static_assert(TResetFruit::BANANA == 0x40000394u,
                  "retail fruit id changed");
    return objectId >= TResetFruit::COCONUT &&
           objectId <= kRedPepperObjectId;
}

J3DModel *heldFruitSource(u32 objectId, u16 nameKey) {
    if (!gpStrategy || !isSupportedFruit(objectId)) return nullptr;
    // All six retail fruit rows, including RedPepper, use the enemy group.
    TIdxGroupObj *group = gpStrategy->mEnemyGroup;
    if (!group) return nullptr;
    for (JGadget::TList_pointer_void::iterator it =
             group->mViewObjList.begin();
         it != group->mViewObjList.end(); ++it) {
        THitActor *actor = static_cast<THitActor *>(*it);
        if (!actor || actor->mObjectID != objectId ||
            actor->mKeyCode != nameKey) {
            continue;
        }
        TLiveActor *fruit = static_cast<TLiveActor *>(actor);
        return fruit->mActorData ? fruit->mActorData->mModel : nullptr;
    }
    return nullptr;
}

J3DModel *heldJumpBaseSource(u32 objectId, u16 nameKey) {
    if (!gpStrategy || objectId != kJumpBaseObjectId) return nullptr;
    // Retail jumpbase_data registers TJumpBase in the object group.
    TIdxGroupObj *group = gpStrategy->mObjectGroup;
    if (!group) return nullptr;
    for (JGadget::TList_pointer_void::iterator it =
             group->mViewObjList.begin();
         it != group->mViewObjList.end(); ++it) {
        THitActor *actor = static_cast<THitActor *>(*it);
        if (!actor || actor->mObjectID != objectId ||
            actor->mKeyCode != nameKey) {
            continue;
        }
        TLiveActor *jumpBase = static_cast<TLiveActor *>(actor);
        return jumpBase->mActorData
            ? jumpBase->mActorData->mModel : nullptr;
    }
    return nullptr;
}

J3DModel *yoshiSource() {
    return gpMarioOriginal && gpMarioOriginal->mYoshi &&
                   gpMarioOriginal->mYoshi->mActor
        ? gpMarioOriginal->mYoshi->mActor->mModel
        : nullptr;
}

void restoreHeap(JKRHeap *heap);

// Existing V6 samples do not store the separate pump frame. Reconstruct a
// deterministic ping-pong pose from the recorded timeline; pause/seek do not
// advance it and the live player's animation state is never used.
f32 pumpFrame(const Ghost::VisualState &state, s16 end) {
    if (end <= 0) return 0;
    const u32 span = static_cast<u32>(end) * 4u;
    const u32 phase = state.visualQf % (span * 2u);
    return static_cast<f32>(phase > span ? span * 2u - phase : phase) * 0.25f;
}


MActor *fluddActor(u8 nozzle, bool body) {
    TWaterGun *gun = gpMarioOriginal ? gpMarioOriginal->mFludd : nullptr;
    if (!gun || nozzle >= 6 || !gun->mNozzleList[nozzle]) return nullptr;
    return body ? *reinterpret_cast<MActor **>(reinterpret_cast<u8 *>(gun) + 0x1cd4)
        : *reinterpret_cast<MActor **>(reinterpret_cast<u8 *>(gun->mNozzleList[nozzle]) + 0x380);
}

u32 nozzleAnimationIndex(u8 nozzle, bool firing) {
    // Spray's table has two extra house/swap pairs before its firing keys.
    return nozzle == TWaterGun::Spray ? (firing ? 5u : 6u)
                                     : (firing ? 2u : 3u);
}

const char kTurboPropName[] __attribute__((section(".rodata.ghost_turbo_prop_name"))) = "chn_back_nozzle_prop";

void animateFludd(J3DModelData *data, MActor *actor, bool body,
                  const Ghost::VisualState &state) {
    // Read the retail key table, but evaluate into private joints at an explicit
    // frame. No MActor::setBck or live frame-controller writes are performed.
    if (!actor || !actor->mAnmData) return;
    const u8 *table = *reinterpret_cast<u8 *const *>(
        reinterpret_cast<const u8 *>(actor->mAnmData) + 0x2c);
    if (!table) return;
    const u32 count = *reinterpret_cast<const u32 *>(table);
    if (!count || count > 16) return;
    const char *const *names = *reinterpret_cast<const char *const *const *>(table + 8);
    const u8 *const *keys = *reinterpret_cast<const u8 *const *const *>(table + 12);
    if (!names || !keys) return;
    const u8 nozzle = state.fludd.mode & 7u;
    const bool firing = (state.fludd.mode & SUSAMUNE_GHOST_FLUDD_SPRAYING) &&
        (!body || nozzle == TWaterGun::Spray);
    u32 index = nozzleAnimationIndex(nozzle, firing);
    if (body) {
        const char *name = firing ? "wg_pump" : "wg_house";
        for (index = 0; index < count; ++index)
            if (names[index] && !strcmp(names[index], name)) break;
    }
    if (index >= count) return;
    const u8 *animation = keys[index];
    if (!animation || *reinterpret_cast<const u16 *>(animation + 0x22) != data->getJointNum()) return;
    const s16 end = *reinterpret_cast<const s16 *>(animation + 2);
    if (end <= 0) return;
    const f32 frame = !firing ? end : body ? pumpFrame(state, end)
        : (state.visualQf % (static_cast<u32>(end) * 4u)) * 0.25f;
    for (u16 i = 0; i < data->getJointNum(); ++i)
        ghostFluddTransform(animation, frame, i,
            reinterpret_cast<J3DTransformInfo *>(reinterpret_cast<u8 *>(data->mJoints[i]) + 0x1c));
    if (!body && nozzle == TWaterGun::Turbo && firing && data->mJointNames) {
        const s32 prop = data->mJointNames->getIndex(kTurboPropName);
        if (prop >= 0 && prop < data->getJointNum()) {
            J3DTransformInfo &pose = *reinterpret_cast<J3DTransformInfo *>(
                reinterpret_cast<u8 *>(data->mJoints[prop]) + 0x1c);
            // Turbo's propeller is a retail callback, absent from private BMDs.
            pose.rx += static_cast<u16>(state.visualQf * 2048u);
        }
    }
}

#pragma clang section text=".foxtrot.text"
u8 yoshiAnimationIndex(const Ghost::VisualState &state) {
    if (state.fludd.mode & SUSAMUNE_GHOST_VISUAL_YOSHI)
        return reinterpret_cast<const u8 *>(&state.fludd)[1];
    // Rider IDs collapse some Yoshi actions; V6 can reconstruct locomotion only.
    static const u8 indices[] = {22, 2, 12, 4, 7, 8, 9, 10, 11,
                                6, 14, 15, 16, 22, 18, 19, 22};
    if (state.animationId < 0xb6 || state.animationId > 0xc6) return 22;
    if (state.animationId == 0xb8 &&
        (state.fludd.mode & SUSAMUNE_GHOST_FLUDD_SPRAYING)) return 13;
    return indices[state.animationId - 0xb6];
}

bool yoshiUpperJoint(const J3DNode *root, const J3DNode *target, u16 &budget) {
    if (!root || !budget) return false;
    --budget;
    if (root == target) return true;
    const J3DNode *child = reinterpret_cast<const J3DNode *>(root->_10);
    while (child && budget) {
        if (yoshiUpperJoint(child, target, budget)) return true;
        child = child->mChildNode;
    }
    return false;
}

s16 sYoshiHeadPitch;
int yoshiHeadCallback(J3DNode *, int stage) {
    if (!stage) {
        Mtx rotation;
        MTXRotRad(rotation, 'z', sYoshiHeadPitch * kAngleToRadians);
        MTXConcat(ghostCurrentMatrix, rotation, ghostCurrentMatrix);
    }
    return 1;
}

void blendYoshiTransform(J3DTransformInfo &a, const J3DTransformInfo &b, f32 t) {
    a.sx += (b.sx - a.sx) * t; a.sy += (b.sy - a.sy) * t;
    a.sz += (b.sz - a.sz) * t;
    a.tx += (b.tx - a.tx) * t; a.ty += (b.ty - a.ty) * t;
    a.tz += (b.tz - a.tz) * t;
    a.rx += static_cast<s16>(static_cast<s16>(b.rx - a.rx) * t);
    a.ry += static_cast<s16>(static_cast<s16>(b.ry - a.ry) * t);
    a.rz += static_cast<s16>(static_cast<s16>(b.rz - a.rz) * t);
}

bool animateYoshi(AttachmentModel &attachment, const Ghost::VisualState &state) {
    MActor *actor = gpMarioOriginal && gpMarioOriginal->mYoshi
        ? gpMarioOriginal->mYoshi->mActor : nullptr;
    J3DModelData *data = attachment.data;
    if (!actor || !actor->mAnmData || !data || !data->mJoints) return false;
    const u16 joints = data->getJointNum();
    if (!joints || joints > kYoshiMaxJointCount) return false;
    for (u16 i = 0; i < joints; ++i)
        if (!data->mJoints[i]) return false;
    const u8 *table = *reinterpret_cast<u8 *const *>(
        reinterpret_cast<const u8 *>(actor->mAnmData) + 0x2c);
    if (!table) return false;
    const u32 count = *reinterpret_cast<const u32 *>(table);
    const u32 index = yoshiAnimationIndex(state);
    const u8 *const *keys = *reinterpret_cast<const u8 *const *const *>(table + 12);
    if (count > 32 || index >= count || !keys || !keys[index]) return false;
    const u8 *animation = keys[index];
    const s16 end = *reinterpret_cast<const s16 *>(animation + 2);
    if (end <= 0 || *reinterpret_cast<const u16 *>(animation + 0x22) != joints)
        return false;
    struct SavedJoint {
        J3DTransformInfo transform;
        int (*callback)(J3DNode *, int);
        u32 calc, oldCalc;
    } saved[kYoshiMaxJointCount];
    const u8 *visual = reinterpret_cast<const u8 *>(&state.fludd);
    const bool recorded = (visual[0] & SUSAMUNE_GHOST_VISUAL_YOSHI) != 0;
    const f32 frame = recorded ? ((visual[2] << 8) | visual[3]) * 0.0625f
        : state.animationPhase * (static_cast<f32>(end) / 4096.0f);
    const bool blend = recorded && index == 15 && visual[4] && count > 24 && keys[24] &&
        *reinterpret_cast<const u16 *>(keys[24] + 0x22) == joints;
    const u8 *upperAnimation = recorded && visual[5] && visual[5] < count
        ? keys[visual[5]] : nullptr;
    if (upperAnimation && *reinterpret_cast<const u16 *>(upperAnimation + 0x22) != joints)
        upperAnimation = nullptr;
    for (u16 i = 0; i < joints; ++i) {
        J3DJoint *joint = data->mJoints[i];
        u8 *raw = reinterpret_cast<u8 *>(joint);
        saved[i].transform = *reinterpret_cast<J3DTransformInfo *>(raw + 0x1c);
        saved[i].callback = joint->mCallback;
        saved[i].calc = *reinterpret_cast<u32 *>(raw + 0x58);
        saved[i].oldCalc = *reinterpret_cast<u32 *>(raw + 0x5c);
        joint->mCallback = nullptr;
        *reinterpret_cast<u32 *>(raw + 0x58) = 0;
        *reinterpret_cast<u32 *>(raw + 0x5c) = 0;
        J3DTransformInfo &transform = *reinterpret_cast<J3DTransformInfo *>(raw + 0x1c);
        ghostFluddTransform(animation, frame, i, &transform);
        if (blend) {
            J3DTransformInfo walk;
            ghostFluddTransform(keys[24], frame, i, &walk);
            blendYoshiTransform(transform, walk, visual[4] / 255.0f);
        }
        u16 budget = joints;
        if (upperAnimation && joints > 18 && yoshiUpperJoint(data->mJoints[18], joint, budget)) {
            const f32 upperFrame = visual[6] *
                (*reinterpret_cast<const s16 *>(upperAnimation + 2) / 255.0f);
            ghostFluddTransform(upperAnimation, upperFrame, i, &transform);
        }
        if (recorded && i == 21) joint->mCallback = yoshiHeadCallback;
    }
    // Calc consumes transforms synchronously; shared retail joints are restored
    // before entry or any live Yoshi work can run.
    sYoshiHeadPitch = recorded ? static_cast<s8>(visual[7]) * 256 : 0;
    attachment.model->J3DModel::calc();
    sYoshiHeadPitch = 0;
    for (u16 i = 0; i < joints; ++i) {
        J3DJoint *joint = data->mJoints[i];
        u8 *raw = reinterpret_cast<u8 *>(joint);
        *reinterpret_cast<J3DTransformInfo *>(raw + 0x1c) = saved[i].transform;
        joint->mCallback = saved[i].callback;
        *reinterpret_cast<u32 *>(raw + 0x58) = saved[i].calc;
        *reinterpret_cast<u32 *>(raw + 0x5c) = saved[i].oldCalc;
    }
    return true;
}
#pragma clang section text=""

__attribute__((noinline)) AttachmentModel *createAttachment(AttachmentModel &attachment, int runner,
                                  AttachmentKind kind, J3DModel *source) {
    memset(&attachment, 0, sizeof(attachment));
    attachment.data = source ? source->mModelData : nullptr;
    attachment.sourceData = attachment.data;
    attachment.runner = runner;
    attachment.kind = kind;
    if (!sAttachmentHeap || !source || !source->mModelData) return nullptr;
    u32 estimate = 0;
    if (!validAttachmentSource(source, &estimate)) return nullptr;
    const bool independent = kind == ATTACHMENT_FLUDD || kind == ATTACHMENT_NOZZLE;
    const void *bmd = independent ? source->mModelData->_4 : nullptr;
    J3DModelData *privateData = nullptr;
    if (independent) {
        for (int i = 0; i < kAttachments; ++i) {
            const AttachmentModel &other = sAttachmentModels[i];
            if (&other == &attachment) break;
            if (other.model && other.kind == kind && other.sourceData == attachment.sourceData) {
                privateData = other.data; break;
            }
        }
    }
    if (independent && !privateData) {
        if (!bmd || memcmp(bmd, "J3D2bmd3", 8) ||
            readBig32(static_cast<const u8 *>(bmd) + 8) > 0x9000u) return nullptr;
        // Bounded retail FLUDD assets; includes loader objects and heap overhead.
        estimate += kind == ATTACHMENT_FLUDD ? 0x5000u : 0x2000u;
    }
    if (sAttachmentHeap->getTotalFreeSize() < estimate) {
        return nullptr;
    }

    attachment.estimatedBytes = estimate;
    attachment.packetState.channelColor = sGhostColor;
    attachment.packetState.tintTevColor = kind == ATTACHMENT_YOSHI;

    JKRHeap *oldHeap = JKRHeap::sCurrentHeap;
    sAttachmentHeap->becomeCurrentHeap();
    const u32 before = sAttachmentHeap->getTotalFreeSize();
    // FLUDD joints are evaluated synchronously into each model's own matrices.
    // Share only private source data; retail joints and draw packets stay separate.
    if (independent) attachment.data = privateData ? privateData
        : J3DModelLoaderDataBase::load(bmd, 0x10040000u);
    void *storage = sAttachmentHeap->alloc(sizeof(J3DModel), 32);
    if (storage && attachment.data) {
        attachment.model =
            new (storage) J3DModel(attachment.data, independent ? 0x20000u : 0u, 1);
        attachment.model->makeDL();
        installAttachmentCallbacks(attachment);
    }
    const u32 after = sAttachmentHeap->getTotalFreeSize();
    attachment.usedBytes = before >= after ? before - after : 0;
    restoreHeap(oldHeap);

    if (!attachment.model || !attachment.model->mJointArray ||
        !attachment.model->mMatPackets || !attachment.model->mShapePackets ||
        !attachment.model->mVtxBuffer ||
        attachment.usedBytes > attachment.estimatedBytes ||
        attachment.usedBytes > kAttachmentInstanceMax) {
        attachment.model = nullptr;
        return nullptr;
    }
    return &attachment;
}

AttachmentRequest desiredAttachment(const Ghost::VisualState &state) {
    AttachmentRequest request = {ATTACHMENT_NONE, nullptr};
    if (state.yoshi) {
        request.kind = ATTACHMENT_YOSHI;
        request.source = yoshiSource();
    } else if (state.heldObjectId) {
        request.kind = ATTACHMENT_HELD;
        request.source = heldFruitSource(state.heldObjectId,
                                         state.heldNameKey);
        if (!request.source) {
            request.source = heldJumpBaseSource(state.heldObjectId,
                                                state.heldNameKey);
        }
    }
    if (!request.source) request.kind = ATTACHMENT_NONE;
    return request;
}

#pragma clang section text=".foxtrot.text"
ModelSlot &runnerSlot(int runner);
void desiredFludd(const Ghost::VisualState &state, AttachmentRequest *out) {
    if (state.yoshi || !(state.fludd.mode & SUSAMUNE_GHOST_FLUDD_PRESENT) ||
        !gpMarioOriginal || !gpMarioOriginal->mFludd) return;
    const u32 nozzle = state.fludd.mode & 7;
    MActor *body = fluddActor(nozzle, true);
    MActor *head = fluddActor(nozzle, false);
    if (body && body->mModel) out[0] = {ATTACHMENT_FLUDD, body->mModel};
    if (head && head->mModel) out[1] = {ATTACHMENT_NOZZLE, head->mModel};
}

bool prepareFludd(AttachmentModel &attachment, int runner,
                  const Ghost::VisualState &state) {
    ModelSlot &mario = runnerSlot(runner);
    Mtx *base = attachment.model->getBaseTRMtx();
    if (attachment.kind == ATTACHMENT_FLUDD) {
        if (!mario.data->mJointNames) return false;
        const s32 chest = mario.data->mJointNames->getIndex("jnt_chest");
        if (chest < 0 || chest >= mario.data->getJointNum()) return false;
        // Retail attaches to the chest joint, not its unrotated parent chain.
        const Mtx &joint = *mario.model->getAnmMtx(chest);
        Mtx tilt;
        // Same default backpack tilt as retail setBaseTRMtx; no live writes.
        MTXRotRad(tilt, 'z', (fabsf(joint[1][0]) - 1.0f) * 0.589048623f);
        MTXConcat(joint, tilt, *base);
    } else {
        AttachmentModel &body = sAttachmentModels[runner * 3 + 1];
        if (!body.model || !body.data->mJointNames) return false;
        const s32 center = body.data->mJointNames->getIndex("nozzle_center");
        if (center < 0 || center >= body.data->getJointNum()) return false;
        MTXCopy(*body.model->getAnmMtx(center), *base);
    }
    // Private model data has no live-Mario callbacks or animation ownership.
    const u8 nozzle = state.fludd.mode & 7u;
    const bool body = attachment.kind == ATTACHMENT_FLUDD;
    animateFludd(attachment.data, fluddActor(nozzle, body), body, state);
    attachment.model->J3DModel::calc();
    if (attachment.kind == ATTACHMENT_NOZZLE && (nozzle == 0 || nozzle == 5)) {
        const s32 muzzle = attachment.data->mJointNames->getIndex("null_G_muzzle");
        if (muzzle < 0 || muzzle >= attachment.data->getJointNum()) return true;
        const Mtx &emitter = *attachment.model->getAnmMtx(muzzle);
        TVec3f current, desired, axis;
        current.set(emitter[0][0], emitter[1][0], emitter[2][0]);
        GhostFludd::direction(state.fludd, desired);
        axis.set(current.y * desired.z - current.z * desired.y,
                 current.z * desired.x - current.x * desired.z,
                 current.x * desired.y - current.y * desired.x);
        const f32 length = ghostSquareRoot(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
        const f32 dot = current.x * desired.x + current.y * desired.y + current.z * desired.z;
        if (length > 0.0001f) {
            const TVec3f origin = {(*base)[0][3], (*base)[1][3], (*base)[2][3]};
            Mtx rotation;
            MTXRotAxisRad(rotation, reinterpret_cast<Vec *>(&axis), atan2f(length, dot));
            MTXConcat(rotation, *base, *base);
            (*base)[0][3] = origin.x; (*base)[1][3] = origin.y; (*base)[2][3] = origin.z;
            attachment.model->J3DModel::calc();
        }
    }
    return true;
}
#pragma clang section text=""

bool attachmentSetMatches(const AttachmentRequest requests[kAttachments]) {
    for (int runner = 0; runner < kAttachments; ++runner) {
        const J3DModelData *desired = requests[runner].source
            ? requests[runner].source->mModelData : nullptr;
        const AttachmentModel &current = sAttachmentModels[runner];
        if (current.kind != requests[runner].kind ||
            current.sourceData != desired) {
            return false;
        }
    }
    return true;
}

void rebuildAttachments(const AttachmentRequest requests[kAttachments]) {
    if (!sAttachmentHeap || attachmentSetMatches(requests)) return;
    // The previous frame may still reference these private display lists.
    GXDrawDone();
    sAttachmentHeap->freeAll();
    memset(sColours, 0, sizeof(sColours));
    memset(sAttachmentModels, 0, sizeof(sAttachmentModels));
    for (int runner = 0; runner < kAttachments; ++runner) {
        if (requests[runner].kind != ATTACHMENT_NONE)
            createAttachment(sAttachmentModels[runner], runner / 3,
                             requests[runner].kind,
                             requests[runner].source);
    }
}

void restoreHeap(JKRHeap *heap) {
    if (heap) heap->becomeCurrentHeap();
    else JKRHeap::sCurrentHeap = nullptr;
}

__attribute__((noinline)) void clearLiveModel(ModelSlot &slot) {
    slot.data = nullptr;
    slot.model = nullptr;
    slot.mtxCalc = slot.upperCalc = nullptr;
    slot.opaque = false;
    slot.opacityConfigured = false;
    slot.colorCallbacksInstalled = false;
}

bool modelStorageReady(const ModelSlot &slot) {
    return slot.data && slot.model &&
           slot.model->mModelData == slot.data &&
           slot.data->mMaterials && slot.data->mShapes &&
           slot.data->getMaterialNum() != 0 && slot.data->mShapeNum != 0 &&
           slot.model->mJointArray &&
           slot.model->mDrawMtxBuf[0] && slot.model->mDrawMtxBuf[1] &&
           slot.model->mNrmMtxBuf[0] && slot.model->mNrmMtxBuf[1] &&
           slot.model->mMatPackets && slot.model->mShapePackets &&
           slot.model->mVtxBuffer;
}

bool loadModel(Appearance appearance) {
    ModelSlot &slot = sSlots[appearance == APPEARANCE_SHADOW ? 0 : 1];
    clearLiveModel(slot);
    if (!slot.heap) return false;
    slot.heap->freeAll();
    const u32 emptyFree = slot.heap->getTotalFreeSize();
    const u32 preflight = appearance == APPEARANCE_MARIO
        ? GhostMarioModel::kAllocationPreflight : kModelAllocationPreflight;
    if (emptyFree < preflight) return false;

    const void *resource = appearance == APPEARANCE_SHADOW
        ? shadowResource()
        : appearance == APPEARANCE_MARIO
            ? JKRFileLoader::getGlbResource("/mario/bmd/ma_mdl1.bmd")
            : piantaResource();
    if (!resource ||
        (appearance == APPEARANCE_SHADOW && !gpScreenTexture)) return false;
    // Mario's retail pollution replacement edits TEX1 image headers in place.
    // All allocation-driving sections precede those headers and stay immutable.
    if (appearance == APPEARANCE_MARIO &&
        (!validBmdHeader(resource, GhostMarioModel::kResourceSize) ||
         Checksum::crc32(resource, GhostMarioModel::kImmutablePrefixSize) !=
             GhostMarioModel::kImmutablePrefixChecksum)) return false;

    JKRHeap *oldHeap = JKRHeap::sCurrentHeap;
    slot.heap->becomeCurrentHeap();
    const u32 loadFlags = appearance == APPEARANCE_SHADOW
        ? kShadowLoadFlags
        : kPiantaLoadFlags;
    slot.data = J3DModelLoaderDataBase::load(resource, loadFlags);
    if (slot.data && appearance == APPEARANCE_MARIO &&
        !GhostMarioModel::prepare(slot.data,
            kSecondaryHeapBase,
            kSecondaryHeapBase +
                SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE)) slot.data = nullptr;
    if (slot.data && slot.data->getJointNum() == kExpectedJointCount) {
        void *storage = slot.heap->alloc(sizeof(J3DModel), 32);
        if (storage) slot.model = new (storage) J3DModel(slot.data, 0, 1);
    }
    if (slot.model && !modelStorageReady(slot)) slot.model = nullptr;
    if (slot.model) {
        const u16 initialId = gpMarioOriginal &&
                                      gpMarioOriginal->mAnimationID <=
                                          SUSAMUNE_GHOST_ANIMATION_ID_MAX
            ? gpMarioOriginal->mAnimationID
            : 0;
        J3DAnmTransform *initial = marioAnimation(initialId, false);
        if (!initial && initialId != 0) initial = marioAnimation(0, false);
        if (initial) {
            slot.mtxCalc = J3DNewMtxCalcAnm(slot.data->_C & 0xfu, initial);
            slot.upperCalc = J3DNewMtxCalcAnm(slot.data->_C & 0xfu, initial);
        }
        if (!slot.mtxCalc || !slot.upperCalc) slot.model = nullptr;
    }
    if (slot.model && appearance == APPEARANCE_SHADOW &&
        !gpScreenTexture->replace(slot.data, kShadowTextureName)) {
        slot.model = nullptr;
    }
    if (slot.model && !configureOpacity(slot, ghostAlpha() == 255))
        slot.model = nullptr;
    if (slot.model && !installColorCallbacks(slot))
        slot.model = nullptr;
    if (slot.model && appearance == APPEARANCE_PIANTA &&
        !validBmd(resource, SUSAMUNE_GHOST_PIANTA_BMD_SIZE,
                  SUSAMUNE_GHOST_PIANTA_BMD_CRC32)) {
        slot.model = nullptr;
    }

    const u32 free = slot.heap->getTotalFreeSize();
    const u32 used = emptyFree >= free ? emptyFree - free : 0;
    restoreHeap(oldHeap);

    if (!slot.model || used > preflight) {
        clearLiveModel(slot);
        return false;
    }
    return true;
}

#if TIMEWARP_LIVE_RACING
// Online: the second slot holds the opponent's Piantissimo or Mario model and
// the player's own ghost keeps Shadow Mario, so the two never look alike.
int onlineModel() { return LiveRace::opponentModel(); }
bool onlineShown() { return LiveRace::opponentShown(); }
bool groupOnline() { return LiveRace::groupState() != nullptr; }
#else
int onlineModel() { return -1; }
bool onlineShown() { return false; }
bool groupOnline() { return false; }
#endif

bool cloneGroupModels(unsigned source) {
    ModelSlot &original = sSlots[source];
    const unsigned other = source ^ 1u;
    JKRExpHeap *heap = sSlots[other].heap;
    u32 estimate;
    if (!heap || !validAttachmentSource(original.model, &estimate, true)) return false;
    u32 shared = 0;
    for (u16 i = 0; i < original.data->getMaterialNum(); ++i)
        shared += alignTo(original.data->mMaterials[i]->countDLSize(), 32u) * 2u +
                  kDisplayListObjectSize + 3u * kAttachmentAllocOverhead;
    if (shared > estimate || estimate * 2u - shared + 2048u >
        SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE - kFixedExpHeapOverhead) return false;
    clearLiveModel(sSlots[other]); clearLiveModel(sSlots[2]); heap->freeAll();
    sSlots[2].heap = heap;
    JKRHeap *previous = JKRHeap::sCurrentHeap;
    heap->becomeCurrentHeap();
    bool ok = true;
    // Retail shared-material DLs keep both instances inside the existing heap.
    // Matrices and packets remain per player; only our private materials share.
    for (unsigned i = 0; i < 2 && ok; ++i) {
        ModelSlot &copy = sSlots[i ? 2 : other];
        copy.data = original.data;
        void *storage = heap->alloc(sizeof(J3DModel), 32);
        if (storage) copy.model = new (storage) J3DModel(copy.data, 0x20000, 1);
        J3DAnmTransform *initial = marioAnimation(0, false);
        if (initial) {
            copy.mtxCalc = J3DNewMtxCalcAnm(copy.data->_C & 0xfu, initial);
            copy.upperCalc = J3DNewMtxCalcAnm(copy.data->_C & 0xfu, initial);
        }
        ok = modelStorageReady(copy) && copy.mtxCalc && copy.upperCalc &&
            configureOpacity(copy, ghostAlpha() == 255) && installColorCallbacks(copy);
    }
    restoreHeap(previous);
    if (!ok) { clearLiveModel(sSlots[other]); clearLiveModel(sSlots[2]); }
    return ok;
}

Appearance selectedAlternative() {
    const int online = onlineModel();
    if (online > 0) return online == 2 ? APPEARANCE_MARIO : APPEARANCE_PIANTA;
    return gSettings.get(SETTING_GHOST_APPEARANCE) == 2
        ? APPEARANCE_MARIO : APPEARANCE_PIANTA;
}

__attribute__((noinline)) ModelSlot &runnerSlot(int runner) {
    if (sLoadedGroup) return sSlots[runner];
    const int online = onlineModel();
    if (online >= 0) {
        // A missing Piantissimo falls back to Shadow Mario; the name tag stays.
        const int opponent = online && sSlots[1].model ? 1 : 0;
        return sSlots[runner ? opponent : opponent ^ 1];
    }
    const int selected = gSettings.get(SETTING_GHOST_APPEARANCE) != 0;
    return sSlots[selected ^ (runner != 0 ? 1 : 0)];
}

__attribute__((noinline)) void refreshColours() {
#if TIMEWARP_LIVE_RACING
    const bool mario = onlineModel() == LiveRace::MODEL_MARIO && sLoadedAlternative == APPEARANCE_MARIO;
    const ResTIMG *source = mario ? MarioColors::sourceTexture() : nullptr;
    for (unsigned runner = 0; runner < (sLoadedGroup ? 3u : 2u); ++runner) {
        ModelSlot &slot = runnerSlot(runner);
        ColourState &cache = sColours[&slot - sSlots];
        const auto *palette = source && (sLoadedGroup || runner == 1)
            ? LiveRace::opponentColours(sLoadedGroup ? runner : 0) : nullptr;
        if (!palette || !palette->mask || !slot.model || slot.data->mShapeNum != 11) {
            cache.ready = false; continue;
        }
        if (cache.ready && cache.source == source && LiveColours::same(cache.palette, *palette)) continue;
        if (!cache.atlas && sLoadedGroup && runner < 2) {
            // Mario-only groups retire Shadow's working copy. Pristine asset
            // masters remain intact for the next model/stage reload.
#if IS_EMULATOR
            static_assert(2 * MarioColorTexture::kAtlasBytes <= SUSAMUNE_GHOST_PIANTA_BMD_SIZE, "colour copies exceed idle Piantissimo work area");
            cache.atlas = reinterpret_cast<u8 *>(kPiantaResourceBase) + runner * MarioColorTexture::kAtlasBytes;
#else
            static_assert(2 * MarioColorTexture::kAtlasBytes <= SUSAMUNE_GHOST_SHADOW_ASSET_BUFFER_SIZE, "colour copies exceed idle Shadow work area");
            cache.atlas = const_cast<u8 *>(reinterpret_cast<const volatile u8 *>(
                SUSAMUNE_GHOST_SHADOW_STAGING_PPC_PTR)) + runner * MarioColorTexture::kAtlasBytes;
#endif
        }
        if (!cache.atlas && sAttachmentHeap)
            cache.atlas = static_cast<u8 *>(sAttachmentHeap->alloc(MarioColorTexture::kAtlasBytes, 32));
        if (!cache.atlas) { cache.ready = false; continue; }
        GXDrawDone();
        const u8 *pixels = reinterpret_cast<const u8 *>(source) + source->mTextureOffset;
        MarioColorTexture::recolor(pixels, cache.atlas, palette->rgb, palette->mask);
        DCStoreRange(cache.atlas, MarioColorTexture::kAtlasBytes); GXInvalidateTexAll();
        ModelColorDraw::initTexture(cache.original, *source, pixels, 256, 256);
        ModelColorDraw::initTexture(cache.custom, *source, cache.atlas, 256, 256);
        cache.source = source; cache.palette = *palette; cache.ready = true;
    }
#endif
}


void *lightSetFor(const Ghost::VisualState &state) {
    if (!gpLightManager || !gpMap) return nullptr;
    void **sets = *reinterpret_cast<void ***>(
        reinterpret_cast<u8 *>(gpLightManager) + 0x14);
    if (!sets) return nullptr;
    // Object lighting is already registered by stage actors. Player lighting
    // is optional in retail stages; never allocate/enable a late draw group.
    u8 *set = reinterpret_cast<u8 *>(sets[1]);
    if (!set || !set[0x20] || !*reinterpret_cast<void **>(set + 0x10)) return nullptr;
    const TVec3f position = {state.x, state.y, state.z};
    const TBGCheckData *ground = nullptr;
    const f32 floor = gpMap->checkGround(state.x, state.y + 25.0f, state.z, &ground);
    int light = ground && (ground->mType & 0x4000u) && floor + 200.0f > state.y
        ? ground->mValue : 0;
    if (gpCubeShadow && gpCubeShadow->getInCubeNo(*reinterpret_cast<const Vec *>(&position)) != 0xffffffffu)
        light = 1;
    // Retail changeLightDrawBuffer accepts an out-of-range equality: bound it.
    if (light < 0 || light >= *reinterpret_cast<int *>(set + 0x1c)) light = 0;
    ghostLightEntry(set, light);
    return set;
}

bool prepareRunner(int runner, const Ghost::VisualState &state) {
    ModelSlot &slot = runnerSlot(runner);
    if (!slot.model || !slot.mtxCalc || !state.visible ||
        !displayEnabled(runner) ||
        (gMenu && gMenu->shown() && !Ghost::observerPaused())) return false;

    J3DAnmTransform *animation =
        marioAnimation(state.animationId, state.yoshi != 0);
    J3DAnmTransform **animationPtr = animationSlot(slot);
    J3DMtxCalc **rootCalc = rootMtxCalcSlot(slot);
    const s16 frameMax = animationFrameMax(animation);
    f32 *frame = animationFrame(animation);
    if (!animation || !animationPtr || !rootCalc || frameMax <= 0 || !frame)
        return false;

    Mtx yaw;
    MTXRotRad(yaw, 'y', static_cast<f32>(state.yaw) * kAngleToRadians);
    yaw[0][3] = state.x;
    yaw[1][3] = state.y;
    yaw[2][3] = state.z;
    MTXCopy(yaw, *slot.model->getBaseTRMtx());

    const f32 savedFrame = *frame;
    J3DMtxCalc *savedCalc = *rootCalc;
    *animationPtr = animation;
    *frame = static_cast<f32>(state.animationPhase) * frameMax /
             static_cast<f32>(SUSAMUNE_GHOST_ANIMATION_PHASE_MAX + 1u);
    *rootCalc = slot.mtxCalc;
    J3DMtxCalc **upperSlot = nullptr;
    J3DAnmTransform *upper = nullptr;
    f32 savedUpperFrame = 0;
    if (!state.yoshi && (state.fludd.mode & SUSAMUNE_GHOST_FLUDD_SPRAYING) &&
        slot.data->mJointNames && (upper = marioAnimation(state.animationId, false, true))) {
        const s32 chest = slot.data->mJointNames->getIndex("chn_chest");
        if (chest > 0 && chest < slot.data->getJointNum()) {
            upperSlot = reinterpret_cast<J3DMtxCalc **>(
                reinterpret_cast<u8 *>(slot.data->mJoints[chest]) + 0x58);
            *reinterpret_cast<J3DAnmTransform **>(reinterpret_cast<u8 *>(slot.upperCalc) - 0x10) = upper;
            savedUpperFrame = *animationFrame(upper);
            *animationFrame(upper) = pumpFrame(state, animationFrameMax(upper));
            *upperSlot = slot.upperCalc;
        }
    }
    slot.model->J3DModel::calc();
    if (upperSlot) { *upperSlot = nullptr; *animationFrame(upper) = savedUpperFrame; }
    *rootCalc = savedCalc;
    *frame = savedFrame;
    return true;
}

bool modelPacketsReady(const ModelSlot &slot) {
    if (!modelStorageReady(slot)) return false;
    for (u16 i = 0; i < slot.data->mShapeNum; ++i) {
        const u8 *packet =
            reinterpret_cast<const u8 *>(slot.model->mShapePackets) +
            static_cast<u32>(i) * kShapePacketStride;
        if (*reinterpret_cast<J3DShape *const *>(
                packet + kShapePacketShapeOffset) != slot.data->mShapes[i] ||
            *reinterpret_cast<Mtx *const *const *>(
                packet + kShapePacketDrawMtxOffset) !=
                slot.model->mDrawMtxBuf[1] ||
            *reinterpret_cast<Mtx33 *const *const *>(
                packet + kShapePacketNrmMtxOffset) !=
                slot.model->mNrmMtxBuf[1] ||
            *reinterpret_cast<u32 *const *>(
                packet + kShapePacketViewNoOffset) !=
                &slot.model->mCurrentViewNo) {
            return false;
        }
    }
    return true;
}

void setAttachmentColor(AttachmentModel &attachment,
                        const Ghost::VisualState &state) {
    attachment.packetState.channelColor.r = 255;
    attachment.packetState.channelColor.g = 255;
    attachment.packetState.channelColor.b = 255;
    attachment.packetState.channelColor.a = sGhostColor.a;
    attachment.packetState.tintTevColor =
        attachment.kind == ATTACHMENT_YOSHI;
    if (!attachment.packetState.tintTevColor) return;
    u8 color = state.yoshi;
    if (color < SUSAMUNE_GHOST_V4_YOSHI_GREEN ||
        color > SUSAMUNE_GHOST_V4_YOSHI_PINK) {
        color = SUSAMUNE_GHOST_V4_YOSHI_GREEN;
    }
    const JUtility::TColor &body = bodyColor[color - 1u];
    attachment.packetState.tevColor.r = body.r;
    attachment.packetState.tevColor.g = body.g;
    attachment.packetState.tevColor.b = body.b;
    attachment.packetState.tevColor.a = sGhostColor.a;
}

AttachmentModel *prepareAttachment(int index,
                                   const AttachmentRequest &request,
                                   const Ghost::VisualState &state) {
    const int runner = index / 3;
    AttachmentModel *attachment = &sAttachmentModels[index];
    J3DModel *source = request.source;
    if (!source || request.kind == ATTACHMENT_NONE ||
        attachment->kind != request.kind ||
        attachment->sourceData != source->mModelData || !attachment->model) {
        return nullptr;
    }
    setAttachmentColor(*attachment, state);
    attachment->model->mBaseScale = source->mBaseScale;

    if (request.kind == ATTACHMENT_FLUDD || request.kind == ATTACHMENT_NOZZLE) {
        if (!prepareFludd(*attachment, runner, state)) return nullptr;
        attachment->model->J3DModel::viewCalc();
        return attachment;
    } else if (request.kind == ATTACHMENT_YOSHI) {
        Mtx yaw;
        MTXRotRad(yaw, 'y', static_cast<f32>(state.yaw) * kAngleToRadians);
        yaw[0][3] = state.x;
        yaw[1][3] = state.y;
        yaw[2][3] = state.z;
        MTXCopy(yaw, *attachment->model->getBaseTRMtx());
        if (!animateYoshi(*attachment, state)) return nullptr;
        attachment->model->J3DModel::viewCalc();
        return attachment;
    } else {
        ModelSlot &mario = runnerSlot(runner);
        if (!mario.data || !mario.model || !mario.data->mJointNames)
            return nullptr;
        const s32 hand = mario.data->mJointNames->getIndex("jnt_hand_R");
        if (hand < 0 || hand >= mario.data->getJointNum()) return nullptr;
        MTXCopy(*mario.model->getAnmMtx(hand),
                *attachment->model->getBaseTRMtx());
    }
    attachment->model->J3DModel::calc();
    attachment->model->J3DModel::viewCalc();
    return attachment;
}

void entryAttachment(AttachmentModel &attachment) {
    if (!attachment.model || !attachment.data) return;
    u32 savedShapeFlags[kYoshiMaxShapeCount];
    const u16 shapeCount = attachment.kind != ATTACHMENT_HELD
        ? attachment.data->mShapeNum : 0;
    for (u16 i = 0; i < shapeCount; ++i) {
        J3DShape *shape = attachment.data->mShapes[i];
        savedShapeFlags[i] = shape ? shape->_8 : 0;
        // An unhatched live Yoshi hides the shared model-data shapes.
        if (shape) shape->_8 &= ~1u;
    }

    u32 savedModes[kYoshiMaxMaterialCount];
    const u16 count = attachment.data->getMaterialNum();
    if (sGhostColor.a != 255) {
        for (u16 i = 0; i < count; ++i) {
            u32 *mode = reinterpret_cast<u32 *>(
                reinterpret_cast<u8 *>(attachment.data->mMaterials[i]) +
                0x08);
            savedModes[i] = *mode;
            *mode = (*mode & ~7u) | 4u;
        }
    }

    // recursiveEntry consumes both shared routes synchronously.
    attachment.model->J3DModel::entry();
    if (sGhostColor.a != 255) {
        for (u16 i = 0; i < count; ++i) {
            u32 *mode = reinterpret_cast<u32 *>(
                reinterpret_cast<u8 *>(attachment.data->mMaterials[i]) +
                0x08);
            *mode = savedModes[i];
        }
    }
    for (u16 i = 0; i < shapeCount; ++i) {
        J3DShape *shape = attachment.data->mShapes[i];
        if (shape) shape->_8 = savedShapeFlags[i];
    }
}

void rebuildPlayerDrawBuffers();

void refreshPlayerPose(JDrama::TGraphics *graphics) {
    if (!sRefreshPlayer || !gpMarioOriginal) return;
    sRefreshPlayer = false;
    // Refresh the paused pose at the retail render boundary, with valid
    // graphics, without running MOVE or advancing gameplay.
    gpMarioOriginal->calcAnim(2, graphics);
    gpMarioOriginal->calcView(graphics);
    rebuildPlayerDrawBuffers();
}

// Player-group members must be full actors: retail clears their collision count.
// Keep the native secondary vtable and give only this object a render callback.
using GhostView = THitActor;
void performGhostView(GhostView *, u32 cue, JDrama::TGraphics *graphics) {
    if (!sRegistered) return;
    if ((cue & (kCueCalcView | kCueEntry)) == 0) return;
    if (cue & kCueCalcView) {
        refreshPlayerPose(graphics);
        Ghost::prepareVisual();
        sGhostColor.a = ghostAlpha();
        AttachmentRequest requests[kAttachments] = {};
        for (int appearance = 0; appearance < MODEL_SLOT_COUNT;
             ++appearance) {
            ModelSlot &slot = sSlots[appearance];
            if (slot.model &&
                !configureOpacity(slot, sGhostColor.a == 255)) {
                clearLiveModel(slot);
            }
        }
        for (int runner = 0; runner < (sLoadedGroup ? 3 : 2); ++runner) {
#if TIMEWARP_LIVE_RACING
            sHaveVisualState[runner] = Ghost::renderVisualState(runner, &sVisualStates[runner]);
#else
            sHaveVisualState[runner] = runner == 0
                ? Ghost::visualState(&sVisualStates[runner])
                : Ghost::secondaryVisualState(&sVisualStates[runner]);
#endif
            sPrepared[runner] = sHaveVisualState[runner] &&
                prepareRunner(runner, sVisualStates[runner]);
            if (!sPrepared[runner]) continue;
            ModelSlot &slot = runnerSlot(runner);
            slot.model->J3DModel::viewCalc();
            sPrepared[runner] = modelPacketsReady(slot);
            if (!sPrepared[runner]) continue;
            if (gpBindShadowManager) {
                TCircleShadowRequest shadow = {};
                const Ghost::VisualState &state = sVisualStates[runner];
                shadow.mTranslation.set(state.x, state.y, state.z);
                shadow.mOffsetY = shadow.mOffsetY2 = 55.0f;
                shadow.mNeedsProjection = 1;
                // Retail projects and bounds this visual-only request;
                // no actor, collision response or gameplay input is added.
                gpBindShadowManager->request(shadow, 0);
            }
            requests[runner * 3] = desiredAttachment(sVisualStates[runner]);
            desiredFludd(sVisualStates[runner], requests + runner * 3 + 1);
        }
        rebuildAttachments(requests);
        refreshColours();
        for (int index = 0; index < kAttachments; ++index) {
            sPreparedAttachments[index] = sPrepared[index / 3]
                ? prepareAttachment(index, requests[index],
                                    sVisualStates[index / 3])
                : nullptr;
        }
    }
    if (cue & kCueEntry) {
        for (int runner = 0; runner < (sLoadedGroup ? 3 : 2); ++runner) {
            ModelSlot &slot = runnerSlot(runner);
            if (!sPrepared[runner] || !modelPacketsReady(slot)) continue;
            void *lighting = lightSetFor(sVisualStates[runner]);
            slot.model->J3DModel::entry();
            for (int part = 0; part < 3; ++part) {
                AttachmentModel *attachment = sPreparedAttachments[runner * 3 + part];
                if (attachment && attachment->model) entryAttachment(*attachment);
            }
            if (lighting) ghostLightExit(lighting);
            sSubmitted[runner] = true;
        }
    }
}

static_assert(sizeof(THitActor) == 0x68, "Retail collision actor size");
static_assert(__builtin_offsetof(THitActor, mNumObjs) == 0x48, "Retail collision count");
alignas(32) u8 sViewStorage[sizeof(GhostView)];
GhostView *sView;
u32 sViewVtable[0xA4 / sizeof(u32)];
void **sViewWord;

bool registerView(TMarDirector *director) {
    static const char kPlayerGroup[] =
        "\x83\x76\x83\x8C\x81\x5B\x83\x84\x81\x5B"
        "\x83\x4F\x83\x8B\x81\x5B\x83\x76";
    JDrama::TNameRef *ref = director->mViewObjRoot->search(kPlayerGroup);
    if (!ref) return false;
    TIdxGroupObj *group = static_cast<TIdxGroupObj *>(ref);
    for (JGadget::TList_pointer_void::iterator it = group->mViewObjList.begin();
         it != group->mViewObjList.end(); ++it) {
        if (*it == sView) {
            sViewWord = &*it;
            return true;
        }
    }
    JKRHeap *nodeHeap = JKRHeap::sCurrentHeap;
    if (!nodeHeap || nodeHeap->getFreeSize() < kRegistrationMinFree)
        return false;
    const u32 oldSize = group->mViewObjList.size();
    group->mViewObjList.push_back(sView);
    if (group->mViewObjList.size() != oldSize + 1) return false;
    auto last = group->mViewObjList.end();
    --last;
    sViewWord = &*last;
    return true;
}

bool retirePlayerDrawBuffers() {
    if (!gpMarioOriginal || !gpMarioOriginal->mDrawBufferA ||
        !gpMarioOriginal->mDrawBufferB) {
        return false;
    }
    gpMarioOriginal->mDrawBufferA->frameInit();
    gpMarioOriginal->mDrawBufferB->frameInit();
    return true;
}

bool privateGhostPacket(const void *packet) {
    const u32 address = reinterpret_cast<u32>(packet);
    return (address >= kPrimaryHeapBase &&
            address - kPrimaryHeapBase < SUSAMUNE_GHOST_MODEL_HEAP_SIZE) ||
           (address >= kSecondaryHeapBase &&
            address - kSecondaryHeapBase < SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE) ||
           (address >= SUSAMUNE_ADDR_MOD_ATTACHMENT_HEAP &&
            address - SUSAMUNE_ADDR_MOD_ATTACHMENT_HEAP < SUSAMUNE_MOD_ATTACHMENT_HEAP_SIZE);
}

bool readableGhostQueue(const void *pointer, u32 size) {
    const u32 address = reinterpret_cast<u32>(pointer);
    if ((address & 3u) || address + size < address) return false;
    if (address >= 0x80000000u && address + size <= 0x81800000u) return true;
    return size && privateGhostPacket(pointer) &&
        privateGhostPacket(reinterpret_cast<const void *>(address + size - 1));
}

bool onlyGhostPackets(J3DPacket *packet, u32 &budget, u32 depth) {
    if (depth > 16) return false;
    for (; packet; packet = packet->mParentPacket) {
        if (!budget || !readableGhostQueue(packet, sizeof(J3DPacket)) ||
            !privateGhostPacket(packet)) return false;
        --budget;
        if (!onlyGhostPackets(packet->mChildPacket, budget, depth + 1)) return false;
        if (packet->vTable == ghostMaterialPacketVtable) {
            if (!readableGhostQueue(packet, sizeof(J3DMatPacket)) ||
                !onlyGhostPackets(static_cast<J3DMatPacket *>(packet)->mShapePacket,
                                  budget, depth + 1)) return false;
        }
    }
    return true;
}

bool stripGhostPacketList(J3DPacket **link, u32 &budget, u32 depth) {
    if (depth > 16) return false;
    while (J3DPacket *packet = *link) {
        if (!budget || !readableGhostQueue(packet, sizeof(J3DPacket))) return false;
        --budget;
        const bool owned = privateGhostPacket(packet);
        if (owned) {
            // A private material cannot retain a native shape after its heap is recycled.
            if (!onlyGhostPackets(packet->mChildPacket, budget, depth + 1)) return false;
        } else if (!stripGhostPacketList(&packet->mChildPacket, budget, depth + 1)) return false;
        if (packet->vTable == ghostMaterialPacketVtable) {
            if (!readableGhostQueue(packet, sizeof(J3DMatPacket))) return false;
            J3DPacket **shapes = reinterpret_cast<J3DPacket **>(
                &static_cast<J3DMatPacket *>(packet)->mShapePacket);
            if (owned ? !onlyGhostPackets(*shapes, budget, depth + 1)
                      : !stripGhostPacketList(shapes, budget, depth + 1)) return false;
        }
        // The field named mParentPacket is retail J3DPacket::mpNext (+4).
        if (owned) *link = packet->mParentPacket;
        else link = &packet->mParentPacket;
    }
    return true;
}

bool stripGhostDrawBuffer(J3DDrawBuffer *buffer, u32 &budget) {
    if (!buffer) return true;
    if (!readableGhostQueue(buffer, sizeof(J3DDrawBuffer)) || buffer->mSize > 0x10000u ||
        !readableGhostQueue(buffer->mFrames, buffer->mSize * sizeof(J3DPacket *))) return false;
    J3DPacket **heads = reinterpret_cast<J3DPacket **>(buffer->mFrames);
    for (u32 i = 0; i < buffer->mSize; ++i)
        if (!stripGhostPacketList(heads + i, budget, 0)) return false;
    return stripGhostPacketList(&buffer->mPacket, budget, 0);
}

__attribute__((noinline)) void clearPreparedPackets() {
    memset(sSubmitted, 0, sizeof(sSubmitted));
    memset(sPrepared, 0, sizeof(sPrepared));
    memset(sPreparedAttachments, 0, sizeof(sPreparedAttachments));
}

void rebuildPlayerDrawBuffers() {
    if (!retirePlayerDrawBuffers()) return;
    if (GhostComparisonNative::displaying()) return;
    TMario *const mario = gpMarioOriginal;
    // Match retail ENTRY visibility and testPerform gates, including Watch's
    // invisible observer. The misleading mIsVisible bit is retail's UNK4
    // suppression flag, so read its audited flags word explicitly.
    const u32 flags = *reinterpret_cast<const u32 *>(&mario->mAttributes);
    if (!(mario->_114 & 2u) || (flags & 0x200004u) ||
        (mario->mPerformFlags & kCueEntry)) return;

    J3DDrawBuffer **const buffers =
        reinterpret_cast<J3DDrawBuffer **>(j3dSys + 0x44);
    J3DDrawBuffer *const oldA = buffers[0], *const oldB = buffers[1];
    buffers[0] = mario->mDrawBufferA;
    buffers[1] = mario->mDrawBufferB;
    // These ENTRY-only retail paths use restored matrices and do not read
    // graphics. Do not perform Mario: that also repeats dirt/fog/shadow work;
    // his begin-buffer cue advances tremble. Yoshi's separate queues survive.
    if ((flags & 0x8000u) && mario->mFludd)
        mario->mFludd->TWaterGun::perform(kCueEntry, nullptr);
    // A ridden Blooper uses the shared object-light queues, which survived
    // restore. Do not insert its packet twice. entryModels only reads status
    // to select Blooper/cart entry; no gameplay or animation update runs here.
    const u32 status = mario->mState;
    mario->mState = status & ~0x10000u;
    mario->entryModels(nullptr);
    mario->mState = status;
    buffers[0] = oldA;
    buffers[1] = oldB;
}

void loadPendingStage() {
    const u32 generation = sPendingGeneration;
    if (generation == sLoadedGeneration) return;
    if (generation != sQuiescedGeneration) {
        // Let Mario retire the previous stage's queued packets first.
        sRegistered = false;
        sQuiescedGeneration = generation;
        return;
    }

    TMarDirector *director = sPendingDirector;
    if (!director || director != gpMarDirector || !director->mViewObjRoot ||
        director->_260 == 0 || generation != sPendingGeneration) {
        return;
    }

    if (!gpMarioOriginal || !gpMarioOriginal->mDrawBufferA ||
        !gpMarioOriginal->mDrawBufferB) {
        return;
    }
    GXDrawDone();
    if (!retirePlayerDrawBuffers()) return;
    clearPreparedPackets();
    memset(sAttachmentModels, 0, sizeof(sAttachmentModels));
    if (sAttachmentHeap) sAttachmentHeap->freeAll();
    memset(sColours, 0, sizeof(sColours));
    clearLiveModel(sSlots[APPEARANCE_SHADOW]);
    clearLiveModel(sSlots[APPEARANCE_PIANTA]);
    clearLiveModel(sSlots[2]);
    loadModel(APPEARANCE_SHADOW);
    sLoadedAlternative = selectedAlternative();
    loadModel(sLoadedAlternative);
    sLoadedGroup = groupOnline(); sLoadedOnlineModel = onlineModel();
    if (sLoadedGroup) cloneGroupModels(sLoadedOnlineModel > 0 && sSlots[1].model ? 1 : sSlots[0].model ? 0 : 1);
    // Paused takeover still needs this render callback if ghost assets fail.
    const bool registered =
        registerView(director) &&
        generation == sPendingGeneration;
    if (!registered) {
        clearLiveModel(sSlots[APPEARANCE_SHADOW]);
        clearLiveModel(sSlots[APPEARANCE_PIANTA]);
        clearLiveModel(sSlots[2]);
    }
    if (generation == sPendingGeneration) {
        sRegistered = registered;
        sLoadedGeneration = generation;
    }
}

}  // namespace

void init() {
    memset(sSlots, 0, sizeof(sSlots));
    memset(sColours, 0, sizeof(sColours));
    memset(sAttachmentModels, 0, sizeof(sAttachmentModels));
    memset(sPreparedAttachments, 0, sizeof(sPreparedAttachments));
    sRegistered = false;
    clearPreparedPackets();
    sPendingDirector = nullptr;
    sPendingGeneration = 0;
    sQuiescedGeneration = 0;
    sLoadedGeneration = 0;
    sLoadedAlternative = APPEARANCE_PIANTA;
    sView = new (sViewStorage) GhostView("Moonshine Ghost Models");
    sView->mObjectType = 7; // NO_COLLISION | NO_ATTACK | NO_DAMAGE.
    // Retail THitActor's table is 0xA4 bytes in JP, US and PAL; perform is +0x20.
    memcpy(sViewVtable, *reinterpret_cast<void **>(sView), sizeof(sViewVtable));
    sViewVtable[8] = reinterpret_cast<u32>(&performGhostView);
    *reinterpret_cast<u32 **>(sView) = sViewVtable;
    sViewWord = nullptr;
#if IS_EMULATOR
    if (!prepareDolphinModelMemory()) return;
#endif
    JKRHeap *oldHeap = JKRHeap::sCurrentHeap;
    sSlots[APPEARANCE_SHADOW].heap = JKRExpHeap::create(
        reinterpret_cast<void *>(kPrimaryHeapBase),
        SUSAMUNE_GHOST_MODEL_HEAP_SIZE, JKRHeap::sRootHeap, false);
    sSlots[APPEARANCE_PIANTA].heap = JKRExpHeap::create(
        reinterpret_cast<void *>(kSecondaryHeapBase),
        SUSAMUNE_GHOST_SECONDARY_HEAP_SIZE, JKRHeap::sRootHeap, false);
    sAttachmentHeap = JKRExpHeap::create(
        reinterpret_cast<void *>(SUSAMUNE_ADDR_MOD_ATTACHMENT_HEAP),
        SUSAMUNE_MOD_ATTACHMENT_HEAP_SIZE, JKRHeap::sRootHeap, false);
    restoreHeap(oldHeap);
}

void beginFrame() {
    clearPreparedPackets();
    // Reuse the stage-change barrier when switching the second heap's model,
    // including after a settings/state restore in the same stage.
    if (sLoadedGeneration == sPendingGeneration &&
        sPendingDirector == gpMarDirector &&
        (sLoadedAlternative != selectedAlternative() || sLoadedGroup != groupOnline() ||
         (groupOnline() && sLoadedOnlineModel != onlineModel()))) {
        u32 generation = sPendingGeneration + 1u;
        sPendingGeneration = generation ? generation : 1;
    }
    loadPendingStage();
}

void beforeStageSetup() {
    sRefreshPlayer = false;
    // Retail never clears this stage-local singleton.
    gpScreenTexture = nullptr;
}

void onStageSetup(TMarDirector *director) {
    // setupObjects runs off-thread. The render thread retires old packets.
    sPendingDirector = director;
    u32 generation = sPendingGeneration + 1u;
    if (generation == 0) generation = 1;
    sPendingGeneration = generation;
}

bool available() {
    return sRegistered && (sSlots[APPEARANCE_SHADOW].model ||
                           sSlots[APPEARANCE_PIANTA].model);
}

bool displayEnabled(unsigned runner) {
    return (sLoadedGroup || runner) && onlineModel() >= 0 ? onlineShown() : Ghost::displayEnabled();
}

bool submitted(bool secondary) {
    return sSubmitted[secondary ? 1 : 0];
}

bool emissionPoint(unsigned runner, unsigned nozzle, unsigned emitter, TVec3f &position) {
    if (runner >= (sLoadedGroup ? 3u : 2u) || nozzle >= 6) return false;
    const AttachmentModel &head = sAttachmentModels[runner * 3 + 2];
    const u8 *row = nozzleBmdData[nozzle];
    if (!head.model || !head.data || !row[0x14] || row[0x14] > 3) return false;
    const unsigned joint = row[0x17 + (emitter % row[0x14]) * 2];
    if (joint >= head.data->getJointNum()) return false;
    const Mtx &matrix = *head.model->getAnmMtx(joint);
    position.set(matrix[0][3], matrix[1][3], matrix[2][3]);
    return true;
}

#pragma clang section text=".foxtrot.text"
bool preserveSavestateBindings(bool (*keep)(const void *word)) {
    const u32 address = reinterpret_cast<u32>(sViewWord);
    if (!keep || !sRegistered || !gpMarDirector ||
        sPendingDirector != gpMarDirector || !gpMarDirector->_260 ||
        sLoadedGeneration != sPendingGeneration || !sView ||
        (address & 3u) || address < 0x80000000u || address > 0x817ffffcu ||
        *sViewWord != sView) return false;
    return keep(sViewWord);
}

#pragma clang section text=""
bool prepareSavestate() {
    // Only the stage heap rewinds; private ghost packets and their links do not.
    u32 budget = 0x4000u;
    if (gpMarioOriginal &&
        (!stripGhostDrawBuffer(gpMarioOriginal->mDrawBufferA, budget) ||
         !stripGhostDrawBuffer(gpMarioOriginal->mDrawBufferB, budget))) return false;
    if (!gpLightManager) return true;
    if (!readableGhostQueue(gpLightManager, 0x18)) return false;
    void **sets = *reinterpret_cast<void ***>(static_cast<u8 *>(gpLightManager) + 0x14);
    if (!sets) return true;
    if (!readableGhostQueue(sets, 2 * sizeof(void *))) return false;
    u8 *set = static_cast<u8 *>(sets[1]);
    if (!set) return true;
    if (!readableGhostQueue(set, 0x24)) return false;
    if (!set[0x20]) return true;
    const int count = *reinterpret_cast<int *>(set + 0x1c);
    u8 **lights = *reinterpret_cast<u8 ***>(set + 0x10);
    if (count < 0 || count > 64 || !readableGhostQueue(lights, count * sizeof(void *))) return false;
    for (int light = 0; light < count; ++light) {
        if (!readableGhostQueue(lights[light], 0x1c)) return false;
        for (u32 offset = 0x14; offset <= 0x18; offset += 4) {
            u8 *object = *reinterpret_cast<u8 **>(lights[light] + offset);
            if (!readableGhostQueue(object, 0x14) ||
                !stripGhostDrawBuffer(*reinterpret_cast<J3DDrawBuffer **>(object + 0x10), budget)) return false;
        }
    }
    return true;
}

#pragma clang section text=".foxtrot.text"
void onSavestateLoaded() {
    rebuildPlayerDrawBuffers();
    clearPreparedPackets();
}
void refreshPlayerAfterTakeover() { sRefreshPlayer = true; }
#pragma clang section text=""

}  // namespace GhostModel
