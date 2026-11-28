/*
ISO.c for Nintendont (Kernel)

Copyright (C) 2014 FIX94

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation version 2.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
*/
#include "Config.h"
#include "ISO.h"
#include "FST.h"
#include "DI.h"
#include "EXI.h"
#include "GCNCard.h"
#include "debug.h"
#include "wdvd.h"
#include "susamune/mem2_map.h"
#include "ISOCacheBanks.h"
#include "susamune/disc_cache_memory.h"

#include "ff_utf8.h"

extern u32 TRIGame;
extern u32 DiscRequested;
extern bool wiiVCInternal;

u32 ISOFileOpen = 0;

#define CACHE_MAX		0x400
#define CACHE_START		((u8*)NIN_MEM2_DISC_CACHE_PHYS_BASE)
#define CACHE_SIZE		NIN_MEM2_DISC_CACHE_SIZE

#undef USE_NAND

#ifdef USE_NAND
static s32 fd = 0;
#endif

typedef struct
{
	u32 Offset;
	u32 Size;
	u8 *Data;
} DataCache;

static u32 CacheInited = 0;
static u32 TempCacheCount = 0;
static u32 CacheEntryCount = 0;
static ISOCacheBanks CacheBanks;
static u32 ExtraCacheAdmitted = 0;
static u8 *DCCache = CACHE_START;
static u32 DCacheLimit = CACHE_SIZE;
static DataCache DC[CACHE_MAX];

extern u32 USBReadTimer;
static FIL GameFile;
static u64 LastOffset64 = ~0ULL;
bool Datel = false;

// CISO: On-disc structure.
// Temporarily loaded into cache memory.
#define CISO_MAGIC	0x4349534F /* "CISO" */
#define CISO_HEADER_SIZE 0x8000
#define CISO_MAP_SIZE_MAX (CISO_HEADER_SIZE - (sizeof(u32) * 2))
#define CISO_MAP_SIZE	1024
#define CISO_BLOCK_SIZE (2*1024*1024)
typedef struct _CISO_t {
	u32 magic;		// "CISO" (0x4349534F)
	u32 block_size;		// usually 2 MB (LE32)
	u8 map[CISO_MAP_SIZE];	// Block map;
} CISO_t;

// CISO: Block map.
// Supports files up to 2 GB when using 2 MB blocks.
static uint16_t ciso_block_map[CISO_MAP_SIZE];
static bool ISO_IsCISO = false;	// Set to 1 for CISO mode.

static bool ISOSeekFile(u64 offset)
{
	if (wiiVCInternal)
		return offset <= 0xFFFFFFFFu && WDVD_FST_LSeek((u32)offset) == offset;
#ifdef USE_NAND
	return IOS_Seek(fd, offset, 0) >= 0;
#else
	return f_lseek(&GameFile, offset) == FR_OK && f_tell(&GameFile) == offset;
#endif
}

static bool ISOReadFile(void *buffer, u32 length)
{
	if (wiiVCInternal)
	{
		sync_before_read(buffer, length);
		return WDVD_FST_Read(buffer, length) == (s32)length;
	}
#ifdef USE_NAND
	return IOS_Read(fd, buffer, length) == (s32)length;
#else
	UINT read = 0;
	return f_read(&GameFile, buffer, length, &read) == FR_OK && read == length;
#endif
}

/* The physical cursor is reusable only after a complete read. */
static bool ISOReadDirectRaw(void *buffer, u32 length, u64 offset)
{
	const u64 end = offset + length;
	if (!ISOFileOpen)
		return false;
	if (!ISO_IsCISO)
	{
		if ((LastOffset64 != offset && !ISOSeekFile(offset)) || !ISOReadFile(buffer, length))
			goto failed;
	}
	else
	{
		u8 *out = (u8 *)buffer;
		while (length)
		{
			const u64 block = offset / CISO_BLOCK_SIZE;
			const u32 within = offset % CISO_BLOCK_SIZE;
			u32 count = CISO_BLOCK_SIZE - within;
			if (count > length)
				count = length;
			if (block >= CISO_MAP_SIZE)
				goto failed;
			const u16 physical = ciso_block_map[block];
			if (physical == 0xFFFF)
				memset(out, 0, count);
			else if (!ISOSeekFile(CISO_HEADER_SIZE + (u32)physical * CISO_BLOCK_SIZE + within) ||
			         !ISOReadFile(out, count))
				goto failed;
			out += count;
			offset += count;
			length -= count;
		}
	}
	LastOffset64 = end;
	USBReadTimer = read32(HW_TIMER);
	return true;

failed:
	// A partial read can leave the file cursor anywhere inside the request.
	LastOffset64 = ~0ULL;
	return false;
}
#if MOONSHINE_LOADING_DIAGNOSTICS
static volatile u32 ReadTiming[3];
void ISOReadTiming(u32 *out){unsigned i;for(i=0;i<3;++i)out[i]=ReadTiming[i];}
static inline bool ISOReadDirect(void *buffer,u32 bytes,u64 offset){
    const u32 began=read32(HW_TIMER);
    const bool ok=ISOReadDirectRaw(buffer,bytes,offset);
    ++ReadTiming[0];ReadTiming[1]+=bytes;ReadTiming[2]+=read32(HW_TIMER)-began;
    return ok;
}
#else
#define ISOReadDirect ISOReadDirectRaw
#endif


// ISO shift offset.
extern u64 ISOShift64;
static u8 isoTmpBuf[0x20] ALIGNED(32);

bool ISOInit()
{
	ExtraCacheAdmitted = 0;
	if(wiiVCInternal)
	{
		if(WDVD_FST_OpenDisc(DiscRequested) != 0)
			Shutdown();
	}
	else
	{
#ifdef USE_NAND
		s32 fd = IOS_Open("/title/00010001/47414645/content/00000002.app", IPC_OPEN_READ);
		if(fd < 0) {
			dbgprintf("ISO:No game found.\r\n");
			return false;
		}
#else
		s32 ret = f_open_char( &GameFile, ConfigGetGamePath(), FA_READ|FA_OPEN_EXISTING );

		if( ret != FR_OK )
			return false;
#endif

#if _USE_FASTSEEK
#ifndef USE_NAND
		/* Setup table */
		u32 tblsize = 4; //minimum default size
		GameFile.cltbl = malloc(tblsize * sizeof(DWORD));
		GameFile.cltbl[0] = tblsize;
		ret = f_lseek(&GameFile, CREATE_LINKMAP);
		if( ret == FR_NOT_ENOUGH_CORE )
		{	/* We need more table mem */
			tblsize = GameFile.cltbl[0];
			free(GameFile.cltbl);
			dbgprintf("ISO:Fragmented, allocating %08x\r\n", tblsize);
			GameFile.cltbl = malloc(tblsize * sizeof(DWORD));
			GameFile.cltbl[0] = tblsize;
			f_lseek(&GameFile, CREATE_LINKMAP);
		}
#endif
#endif /* _USE_FASTSEEK */
	}

	/* Setup direct reader */
	ISOFileOpen = 1;
	LastOffset64 = ~0ULL;
	ISO_IsCISO = false;

	/* Check for CISO format. */
	CISO_t *tmp_ciso = (CISO_t*)malloca(0x8000, 0x20);
	if (!tmp_ciso || !ISOReadDirect(tmp_ciso, 0x8000, 0))
	{
		free(tmp_ciso);
		goto failed;
	}
	if (tmp_ciso->magic == CISO_MAGIC)
	{
		// Only CISOs with 2 MB block sizes are supported.
		u32 block_size = ((tmp_ciso->block_size >> 24) & 0x000000FF) |
				 ((tmp_ciso->block_size >>  8) & 0x0000FF00) |
				 ((tmp_ciso->block_size <<  8) & 0x00FF0000) |
				 ((tmp_ciso->block_size << 24) & 0xFF000000);
		if (block_size == CISO_BLOCK_SIZE)
		{
			// CISO has 2 MB blocks.

			/**
			 * Initialize the CISO block map.
			 * Valid entries:
			 * - 0: Empty block.
			 * - 1: Used block.
			 *
			 * FIXME: Currently handling other values
			 * as "used" blocks. An invalid value
			 * should cause an error.
			 */
			uint16_t physBlockIdx = 0;
			int i;
			for (i = 0; i < CISO_MAP_SIZE; i++)
			{
				if (tmp_ciso->map[i])
				{
					// Used block.
					ciso_block_map[i] = physBlockIdx;
					physBlockIdx++;
				}
				else
				{
					// Empty block.
					ciso_block_map[i] = 0xFFFF;
				}
			}

			// Enable CISO mode.
			ISO_IsCISO = true;
		}
	}
	free(tmp_ciso);

	/* Set Low Mem */
	if (!ISOReadDirect(isoTmpBuf, 0x20, ISOShift64))
		goto failed;
	memcpy((void*)0x0, isoTmpBuf, 0x20);
	sync_after_write((void*)0x0, 0x20); //used by game so sync it
	/* Get BI2.bin region code */
	if (!ISOReadDirect(isoTmpBuf, sizeof(BI2region), 0x458 + ISOShift64))
		goto failed;
	memcpy(&BI2region, isoTmpBuf, sizeof(BI2region));
	/* Reset Cache */
	CacheInited = 0;

	if ((read32(0) == 0x474E4845) && (read32(4) == 0x35640000))
	{
		u32 DatelName[2];
		if (!ISOReadDirect(isoTmpBuf, 2 * sizeof(u32), 0x19848 + ISOShift64))
			goto failed;
		memcpy(DatelName, isoTmpBuf, 2 * sizeof(u32));
		if ((DatelName[0] == 0x20446174) && ((DatelName[1] >> 16) == 0x656C))
			Datel = true;
	}
	return true;

failed:
	ISOClose();
	return false;
}

void ISOClose()
{
	CacheInited = 0;
	ExtraCacheAdmitted = 0;
	if(ISOFileOpen)
	{
		if(wiiVCInternal)
			WDVD_FST_Close();
		else
		{
#ifdef USE_NAND
			IOS_Close(fd);
#else
			f_close( &GameFile );
#if _USE_FASTSEEK
			free(GameFile.cltbl);
			GameFile.cltbl = NULL;
#endif /* _USE_FASTSEEK */
#endif
		}
	}
	ISOFileOpen = 0;
	ISO_IsCISO = false;
}

static int ISOExtraCacheProofValid(u32 layout,u32 game)
{
    const struct MoonshineCacheMemoryProof *proof=(const void*)NIN_MEM2_DISC_CACHE_PROOF_PHYS_BASE;
    const struct MoonshineGhostMemoryProof *boot=(const void*)MOONSHINE_GHOST_PROOF_PHYS_BASE;
    sync_before_read((void*)proof,sizeof(*proof));sync_before_read((void*)boot,sizeof(*boot));
    return MoonshineCacheMemoryProofValid(proof,boot,game,layout);
}
static void ISOExtraCacheReport(u32 bytes,u32 banks)
{
    u32 *out=(void*)NIN_MEM2_DISC_CACHE_STATUS_PHYS_BASE;
    memset32(out,0,32);out[0]=MS_CACHE_PROOF_MAGIC;out[1]=NIN_MEM2_DISC_CACHE_EXTRA_LAYOUT_ID;
    out[2]=bytes;out[3]=banks;sync_after_write(out,32);
}
int ISOAdmitExtraCache(u32 layout)
{
    const u32 game = ConfigGetGameID();
    if (!ISOFileOpen || CacheInited || TRIGame || wiiVCInternal || !layout ||
        layout != NIN_MEM2_DISC_CACHE_EXTRA_LAYOUT_ID || !ISOExtraCacheProofValid(layout,game) ||
        (game != 0x474D534Au && game != 0x474D5345u && game != 0x474D5350u)) return 0;
    ExtraCacheAdmitted = 1;
    return 1;
}

static void ISOSetupCacheBanks(void)
{
    static const ISOCacheBank extra[] = {
#define ISO_CACHE_BANK_ROW(base, size) { (u8 *)(base), (size) },
        NIN_MEM2_DISC_CACHE_EXTRA_BANKS(ISO_CACHE_BANK_ROW)
#undef ISO_CACHE_BANK_ROW
        { 0, 0 }
    };
    u32 i, total = 0;
    memset32(&CacheBanks, 0, sizeof(CacheBanks));
    if (DCacheLimit && !ISOCacheAddBank(&CacheBanks, DCCache, DCacheLimit)) DCacheLimit = 0;
    const u32 baseCount = CacheBanks.count;
    if (ExtraCacheAdmitted && !TRIGame && !wiiVCInternal) {
        for (i = 0; i + 1 < sizeof(extra) / sizeof(extra[0]); ++i) {
            if (extra[i].size > ISO_CACHE_EXTRA_MAX - total ||
                ISOCacheOverlap(extra[i].data, extra[i].size, CACHE_START, CACHE_SIZE) ||
                ISOCacheOverlap(extra[i].data, extra[i].size, DI_READ_BUFFER, NIN_MEM2_DI_SCRATCH_SIZE) ||
                !ISOCacheAddBank(&CacheBanks, extra[i].data, extra[i].size)) {
                CacheBanks.count = baseCount;
                CacheBanks.largest = DCacheLimit;
                ExtraCacheAdmitted = 0;
                break;
            }
            total += extra[i].size;
        }
    }
    DCacheLimit = CacheBanks.largest;
    ISOExtraCacheReport(ExtraCacheAdmitted ? total : 0, CacheBanks.count);
}

void ISOSetupCache()
{
#ifdef USE_NAND
	return;
#endif

	if(ISOFileOpen == 0 || CacheInited)
		return;

	DCCache = CACHE_START;
	DCacheLimit = CACHE_SIZE;
	/* Setup Caching */
	if(TRIGame)
	{
		//AMBB buffer is before cache
		DCCache += 0x10000;
		DCacheLimit -= 0x10000;
		//triforce buffer is after cache
	//	DCacheLimit -= 0x300000;
	}
	else
	{
		u32 MemCardSize = 0;
		if (ConfigGetConfig(NIN_CFG_MEMCARDEMU))
		{
			// Get the total card size from GCNCard.c.
			MemCardSize = GCNCard_GetTotalSize();
		}
		/* Card admission checks this too; never underflow the cache bound. */
		if (MemCardSize >= DCacheLimit)
			DCacheLimit = 0;
		else
		{
			DCCache += MemCardSize; //memcard is before cache
			DCacheLimit -= MemCardSize;
		}
	}
	memset32(DC, 0, sizeof(DataCache)* CACHE_MAX);

	ISOSetupCacheBanks();
	TempCacheCount = 0;
	CacheEntryCount = 0;

	CacheInited = 1;
}

void ISOSeek(u32 Offset)
{
	if(ISOFileOpen == 0)
		return;

	const u64 offset = (u64)Offset + ISOShift64;
	if (LastOffset64 == offset)
		return;
	LastOffset64 = ~0ULL;
	u64 physical = offset;
	if (ISO_IsCISO)
	{
		const u64 block = offset / CISO_BLOCK_SIZE;
		if (block >= CISO_MAP_SIZE || ciso_block_map[block] == 0xFFFF)
			return;
		physical = CISO_HEADER_SIZE + (u32)ciso_block_map[block] * CISO_BLOCK_SIZE + offset % CISO_BLOCK_SIZE;
	}
	if (ISOSeekFile(physical))
		LastOffset64 = offset;
}

const u8 *ISORead(u32* Length, u32 Offset)
{
	const u64 Offset64 = (u64)Offset + ISOShift64;
	/* A large DVD request must not spill past the cache into state staging.
	 * DI's existing loop consumes the bounded scratch chunk and asks again. */
	if(CacheInited == 0 || DCacheLimit == 0 || *Length > DCacheLimit)
	{
		const u32 limit = GetDIBufferLimit();
		if (*Length > limit)
			*Length = limit;
		if (ISOReadDirect(DI_READ_BUFFER, *Length, Offset64))
			return DI_READ_BUFFER;
		*Length = 0;
		return NULL;
	}
	if (*Length == 0)
		return DI_READ_BUFFER;
	u32 i;

	for( i = 0; i < CacheEntryCount; ++i )
	{
		if(DC[i].Size == 0) continue;
		if( Offset >= DC[i].Offset && Offset - DC[i].Offset < DC[i].Size )
		{
			//dbgprintf("DI: Cached Read Offset:%08X Size:%08X Buffer:%p\r\n", DC[i].Offset, DC[i].Size, DC[i].Data );
			/* DI consumes bounded pieces before patching the complete request.
			 * Keep its cached prefix rather than reading those bytes again. */
			u32 available = DC[i].Size - (Offset - DC[i].Offset);
			if (*Length > available) *Length = available;
			return DC[i].Data + (Offset - DC[i].Offset);
		}
	}

	u32 cacheLength = *Length;
	if( (Offset64 == LastOffset64) && (*Length < 0x8000) )
	{	//pre-load data, guessing
		u32 OriLength = *Length;
		while((cacheLength += OriLength) < 0x10000) ;
		if (cacheLength > DCacheLimit) cacheLength = DCacheLimit;
	}
	u32 cacheOffset = Offset;
	u32 cachePrefix = (u32)Offset64 & 511u;
	/* Prepend only existing disc bytes; trim speculative read-ahead to a
	 * sector boundary without dropping requested bytes or extending EOF. */
	if (cachePrefix <= Offset && cachePrefix <= DCacheLimit - cacheLength)
	{
		cacheOffset -= cachePrefix;
		cacheLength += cachePrefix;
		u32 alignedLength = cacheLength & ~511u;
		if (alignedLength >= *Length + cachePrefix)
			cacheLength = alignedLength;
	}
	else cachePrefix = 0;
	/* Read-ahead belongs to the cache, not the caller's output length. */

	// case we ran out of positions
	if( TempCacheCount >= CACHE_MAX )
		TempCacheCount = 0;

	/* A fill never crosses a physical bank or includes its alignment padding. */
	u8 *destination = ISOCacheTake(&CacheBanks, cacheLength);
	/* Retain entries outside the bytes being overwritten on this lap. */
	for (i = 0; i < CacheEntryCount; ++i)
		if (ISOCacheOverlap(DC[i].Data, DC[i].Size, destination, cacheLength))
			DC[i].Size = 0;

	if (!ISOReadDirect(destination, cacheLength, Offset64 - cachePrefix))
	{
		// A speculative prefix/read-ahead may fail past EOF; retry only the requested bytes.
		const u32 limit = GetDIBufferLimit();
		if (*Length > limit)
			*Length = limit;
		if (ISOReadDirect(DI_READ_BUFFER, *Length, Offset64))
			return DI_READ_BUFFER;
		*Length = 0;
		return NULL;
	}

	const u32 pos = TempCacheCount++;
	if (CacheEntryCount < TempCacheCount) CacheEntryCount = TempCacheCount;
	DC[pos].Data = destination;
	DC[pos].Offset = cacheOffset;
	DC[pos].Size = cacheLength;
	return destination + cachePrefix;
}
