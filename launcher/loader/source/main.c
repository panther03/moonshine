/*

Nintendont (Loader) - Playing Gamecubes in Wii mode on a Wii U

Copyright (C) 2013  crediar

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
#include <gccore.h>
#include <sys/param.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/lwp_threads.h>
#include <wiiuse/wpad.h>
#include <wiidrc/wiidrc.h>
#include <wupc/wupc.h>
#include <di/di.h>
#include <unistd.h>

#include "exi.h"
#include "dip.h"
#include "global.h"
#include "font.h"
#include "FPad.h"
#include "menu.h"
#include "MemCard.h"
#include "Patches.h"
#include "kernel_zip.h"
#include "kernelboot_bin.h"
#include "multidol_ldr_bin.h"
#include "stub_bin.h"
#include "titles.h"
#include "ipl.h"
#include "HID.h"
#include "TRI.h"
#include "Config.h"
#include "wdvd.h"
#include "b64/cdecode.h"
#include "vi_encoder.h"
#include "SusamuneMod.h"
#include "SusamuneIni.h"
#include "SusamuneGhostDirs.h"
#include "SusamuneMenu.h"
#include "SusamuneMusic.h"
#include "SusamuneShadowAsset.h"
#include "SusamuneTheme.h"
#include "SusamuneThemeFiles.h"
#include "MoonshineData.h"
#include "MoonshineMem2Audit.h"
#include "MoonshineGhostMemory.h"
#include "SusamuneText.h"
#include "susamune/mem2_map.h"

#include "ff_utf8.h"
#include "diskio.h"
// from diskio.c
extern DISC_INTERFACE *driver[_VOLUMES];

extern void __exception_setreload(int t);
extern void __SYS_ReadROM(void *buf,u32 len,u32 offset);
extern u32 __SYS_GetRTC(u32 *gctime);

extern syssram* __SYS_LockSram();
extern u32 __SYS_UnlockSram(u32 write);
extern u32 __SYS_SyncSram(void);

static u8 patchID[8] = {0};
static u8 playlog_name[0x2B] = {0}; //can be larger, but the playlog's can't
static u8 useCustom = 0;

static u32 jingle = 0;

static u8 multAddr = 0;

#define STATUS			((void*)0x90004100)
#define STATUS_LOADING	(*(volatile unsigned int*)(0x90004100))
#define STATUS_SECTOR	(*(volatile unsigned int*)(0x90004100 + 8))
#define STATUS_DRIVE	(*(float*)(0x9000410C))
#define STATUS_GB_MB	(*(volatile unsigned int*)(0x90004100 + 16))
#define STATUS_ERROR	(*(volatile unsigned int*)(0x90004100 + 20))

static bool BuildDevicePathN(char *out, size_t outSize, const char *path,
	size_t pathLength, const char *suffix)
{
	const char *device;
	size_t deviceLength;
	size_t suffixLength;
	size_t used;

	if (out == NULL || outSize == 0 || path == NULL || suffix == NULL)
		return false;
	device = GetRootDevice();
	if (device == NULL)
		return false;
	deviceLength = strlen(device);
	suffixLength = strlen(suffix);
	if (deviceLength >= outSize || outSize - deviceLength <= 1)
		return false;
	used = deviceLength + 1;
	if (pathLength >= outSize - used)
		return false;
	used += pathLength;
	if (suffixLength >= outSize - used)
		return false;

	memcpy(out, device, deviceLength);
	out[deviceLength] = ':';
	memcpy(out + deviceLength + 1, path, pathLength);
	memcpy(out + used, suffix, suffixLength + 1);
	return true;
}

static bool BuildDevicePath(char *out, size_t outSize, const char *path,
	const char *suffix)
{
	if (path == NULL)
		return false;
	return BuildDevicePathN(out, outSize, path, strlen(path), suffix);
}

static bool BuildSiblingPath(char *out, size_t outSize, const char *gamePath,
	const char *name)
{
	const char *slash;

	if (gamePath == NULL)
		return false;
	slash = strrchr(gamePath, '/');
	if (slash == NULL)
		return false;
	return BuildDevicePathN(out, outSize, gamePath,
		(size_t)(slash - gamePath) + 1, name);
}

static void __attribute__((noinline)) LoadIplFonts(void)
{
	u8 chunk[0x100] ATTRIBUTE_ALIGN(32);
	u32 offset;

	// EXI DMA needs MEM1. Copy each DMA-sized chunk to the final MEM2 alias.
	for (offset = 0; offset < 0x50000u; offset += sizeof(chunk))
	{
		__SYS_ReadROM(chunk, sizeof(chunk), 0x1AFF00u + offset);
		memcpy((void*)(0xD3100000u + offset), chunk, sizeof(chunk));
	}
	DCInvalidateRange((void*)0x93100000, 0x50000u);
}

#define HW_DIFLAGS		0xD800180
#define MEM_PROT		0xD8B420A

#define IOCTL_ExecSuspendScheduler	1

static GXRModeObj *vmode = NULL;

//Playlog stuff
#define ALIGN32(x) (((x) + 31) & ~31)
#define SECONDS_TO_2000 946684800LL
#define TICKS_PER_SECOND 60750000LL

//! Should be 32 byte aligned
static const char PLAYRECPATH[] ATTRIBUTE_ALIGN(32) = "/title/00000001/00000002/data/play_rec.dat";

typedef struct _PlayRec
{
	u32 checksum;
	union
	{
		u32 data[31];
		struct
		{
			u16 name[42];
			u64 ticks_boot;
			u64 ticks_last;
			char title_id[6];
			char unknown[18];
		} ATTRIBUTE_PACKED;
	};
} PlayRec;

static u64 getWiiTime(void)
{
	time_t uTime = time(NULL);
	return TICKS_PER_SECOND * (uTime - SECONDS_TO_2000);
}

int Playlog_Set(void)
{
	if(ncfg->SkipPlaylog)
		return -1;

	s32 res = -1;
	//u32 sum = 0;
	u8 i;

	// open play_rec.dat
	s32 fd = IOS_Open(PLAYRECPATH, IPC_OPEN_RW);
	if(fd < 0)
		return fd;

	PlayRec * playrec_buf = memalign(32, ALIGN32(sizeof(PlayRec)));
	if(!playrec_buf)
		goto cleanup;

	// read play_rec.dat
	if(IOS_Read(fd, playrec_buf, sizeof(PlayRec)) != sizeof(PlayRec))
		goto cleanup;

	if(IOS_Seek(fd, 0, 0) < 0)
		goto cleanup;

#if 0
	// determine if the internal name should be used
	bool isEqual = true;
	u16 hbcTitle[16] = {0x48,0x6F,0x6D,0x65,0x62,0x72,0x65,0x77,0x20,0x43,0x68,0x61,0x6E,0x6E,0x65,0x6C};
	for(i = 0; i < 16; i++) {
		if(playrec_buf->name[i] != hbcTitle[i]) {
			isEqual = false;
			break;
		}
	}
#endif

	//if(isEqual || useCustom) {
	{
		// convert string to wchar
		for(i = 0; i < 42; i++)
			playrec_buf->name[i] = playlog_name[i];

		//only 21 characters per line in the message board log
#if 0
		//this should do it, it's intended to correct the internal title
		if(playrec_buf->name[0x15] != 0 && !useCustom) { //means second line is used
			int copy = 0;
			int find = 0;
			for(find = 0x15; find > 1; --find) {
				if(playrec_buf->name[find] == 0x20) {
					//need to copy to the 2nd line
					for(copy = find; copy < 0x15; ++copy)
						playrec_buf->name[copy] = 0x20;
					
					for(copy = 0; copy < 0x15; ++copy)
						playrec_buf->name[0x15 + copy] = playlog_name[find + copy + 1];
					
					break;
				}
			}
		}
#endif
		// update boot time
		u64 stime = getWiiTime();
		playrec_buf->ticks_boot = stime;

		// calc checksum
		//for(i = 0; i < 31; i++)
			//sum += playrec_buf->data[i];

		// If a crash occurs, next sysmenu load will use wrong info,
		// this prevents that from happening
		playrec_buf->checksum = 0;

		if(IOS_Write(fd, playrec_buf, sizeof(PlayRec)) != sizeof(PlayRec))
			goto cleanup;

		res = 0;
	}

cleanup:
	free(playrec_buf);
	IOS_Close(fd);
	return res;
}

void ConvertName(u8* name, u8 pos, u32 val)
{
	name[pos]   = val >> 24;
	name[pos+1] = val >> 16;
	name[pos+2] = val >> 8;
	name[pos+3] = val;
}

#if 1
// Perhaps not the most ideal but this should solve conflicts between global and per-game
static bool patchOnce = false;

static bool FilePatchRoom(u32 used, u32 needed)
{
	return used <= NIN_MEM2_FILE_PATCH_SIZE - sizeof(u32) &&
		needed <= NIN_MEM2_FILE_PATCH_SIZE - sizeof(u32) - used;
}

static bool app_loadgameconfig(u8 *tempgameconf, u32 tempgameconfsize)
{
	if(patchOnce)
		return true;

	// initialize memory to 0
	vu32* CCdirect = (vu32*)0x932F009C;
	*CCdirect = 0;
	DCFlushRange((void*)CCdirect, 0x4);

	u32 ret;
	s32 gameidmatch, maxgameidmatch = -1, maxgameidmatch2 = -1;
	u32 i, parsebufpos;
	u32 codeaddr, codeval, start, end, pos; //codeoffset (searchNpoke)
	u32 codeaddr2, codeval2; //for pokeifequal
	char nameStr1[0x16];
	char nameStr2[0x16];
	u32 n1 = 0, n2 = 0, n3 = 0, n4 = 0, n5 = 0, n6 = 0, n7 = 0, n8 = 0, n9 = 0, n10 = 0; //to allow greater control
	patchOnce = true;
	
	//u32 temp, tempoffset = 0; //searchNpoke
	char parsebuffer[18];
	u32 patch_count = 0;
	u32 patch_address = NIN_MEM2_FILE_PATCH_PPC_BASE + sizeof(u32);
	vu32* patch_cntAddr = (vu32*)NIN_MEM2_FILE_PATCH_PPC_BASE;
	u32 memIncrement = 0;
	
	const char *discid = (const char *)patchID; //just a copy of gameid6
	
	for (maxgameidmatch = 0; maxgameidmatch <= 6; maxgameidmatch++)
	{
		i = 0;
		while (i < tempgameconfsize)
		{
			maxgameidmatch2 = -1;
			while (maxgameidmatch != maxgameidmatch2)
			{
				while (i != tempgameconfsize && tempgameconf[i] != ':')
					i++;
				if (i == tempgameconfsize)
					break;
				while ((tempgameconf[i] != 10 && tempgameconf[i] != 13) && (i != 0))
					i--;
				if (i != 0)
					i++;
				parsebufpos = 0;
				gameidmatch = 0;
				while (tempgameconf[i] != ':')
				{
					if (tempgameconf[i] == '?')
					{
						parsebuffer[parsebufpos] = discid[parsebufpos];
						parsebufpos++;
						gameidmatch--;
						i++;
					}
					else if (tempgameconf[i] != 0 && tempgameconf[i] != ' ')
						parsebuffer[parsebufpos++] = tempgameconf[i++];
					else if (tempgameconf[i] == ' ')
						break;
					else
						i++;
					if (parsebufpos == 8)
						break;
				}
				parsebuffer[parsebufpos] = 0;
				if (strncasecmp("DEFAULT", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 7)
				{
					gameidmatch = 0;
					goto idmatch;
				}
				if (strncasecmp(discid, parsebuffer, strlen(parsebuffer)) == 0)
				{
					gameidmatch += strlen(parsebuffer);
				idmatch:
					if (gameidmatch > maxgameidmatch2)
						maxgameidmatch2 = gameidmatch;
				}
				while ((i != tempgameconfsize) && (tempgameconf[i] != 10 && tempgameconf[i] != 13))
					i++;
			}
			while (i != tempgameconfsize && tempgameconf[i] != ':')
			{
				parsebufpos = 0;
				while ((i != tempgameconfsize) && (tempgameconf[i] != 10 && tempgameconf[i] != 13))
				{
					if (tempgameconf[i] != 0 && tempgameconf[i] != ' ' && tempgameconf[i] != '(' && tempgameconf[i] != ':')
						parsebuffer[parsebufpos++] = tempgameconf[i++];
					else if (tempgameconf[i] == ' ' || tempgameconf[i] == '(' || tempgameconf[i] == ':')
						break;
					else
						i++;
					if (parsebufpos == 17)
						break;
				}
				parsebuffer[parsebufpos] = 0;
				//if (!autobootcheck)
				{

					//if (strncasecmp("dolpatch", parsebuffer,strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 8)
					//{
					//	ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeaddr);
					//	if (ret == 1)
					//	{
					//		
					//	}
					//}
					if (strncasecmp("poke", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 4)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x , %x", (unsigned int *)&codeaddr, (unsigned int *)&codeval);
						if (ret == 2)
						{
							if (!FilePatchRoom(memIncrement, 8)) goto overflow;
							codeaddr &= 0x0FFFFFFF;
							memcpy((void*)patch_address+memIncrement, &codeaddr, 4);
							memIncrement += 4;
							memcpy((void*)patch_address+memIncrement, &codeval, 4);
							
							//DCFlushRange((void*)patch_address+memIncrement-4, 8);
							
							memIncrement += 4;
							++patch_count;
						}
					}
					if (strncasecmp("pokeifequal", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 11)
					{
						ret = sscanf((char *)(tempgameconf + i), "( %x , %x , %x , %x", (unsigned int *)&codeaddr, (unsigned int *)&codeval, (unsigned int *)&codeaddr2, (unsigned int *)&codeval2);
						if (ret == 4)
						{
							if (!FilePatchRoom(memIncrement, 16)) goto overflow;
							//this won't work if the dol hasn't loaded yet
						//	if(*(u32*)codeaddr == codeval) {
								
								// What this does is copy the condition with the address tweaked
								// since all writes need to be 32-bit aligned, we can identify any
								// unaligned addresses as conditions in the kernel.
								// Doing this allows patching games like Zelda MQ and Sonic Gems.
								
								codeaddr &= 0x0FFFFFFF;
								codeaddr |= 1;
								memcpy((void*)patch_address+memIncrement, &codeaddr, 4);
								memIncrement += 4;
								memcpy((void*)patch_address+memIncrement, &codeval, 4);
								memIncrement += 4;
								++patch_count; // necessary for loop
								
								codeaddr2 &= 0x0FFFFFFF;
								memcpy((void*)patch_address+memIncrement, &codeaddr2, 4);
								memIncrement += 4;
								memcpy((void*)patch_address+memIncrement, &codeval2, 4);
								//DCFlushRange((void*)patch_address+memIncrement-4, 8);
								memIncrement += 4;
								++patch_count;
						//	}
						}
					}
					if (strncasecmp("rand", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 4)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x , %x , %x , %x , %x", (unsigned int *)&codeaddr, (unsigned int *)&start, (unsigned int *)&end, (unsigned int *)&pos, (unsigned int *)&codeval);
						if (ret == 5)
						{
							if (!FilePatchRoom(memIncrement, 8)) goto overflow;
							//rand(801A5084, u32 start, u32 end, u8 pos, u32 initial_value)
							
							//first set the address
							codeaddr &= 0x0FFFFFFF;
							memcpy((void*)patch_address+memIncrement, &codeaddr, 4);
							memIncrement += 4;
							
							//secure some values
							if(start >= end) {
								start = 0;
								end = 1;
							}
							
							u8 size = 0;
							if(end <= 0xFFFF)
								size = 16;
							if(end <= 0xFF)
								size = 24;
							
							//if(pos > 3)
							//	pos = 0;
							
							u32 rval = rand() % (end + 1 - start) + start;
							
							if(!size) { // u32
								codeval = rval;
							}
							else if(size == 16) {
								if(pos == 1) {
									codeval &= 0xFFFF;
									codeval |= rval << size;
								} else {
									codeval &= 0xFFFF0000;
									codeval |= rval;
								}
							}
							else if(size == 24) { //u8
								if(pos == 1) {
									codeval &= 0xFFFFFF;
									codeval |= rval << size;
								}
								else if(pos == 2) {
									codeval &= 0xFF00FFFF;
									codeval |= rval << 16;
								}
								else if(pos == 3) {
									codeval &= 0xFFFF00FF;
									codeval |= rval << 8;
								}
								else {
									codeval &= 0xFFFFFF00;
									codeval |= rval;
								}
							}
							
							memcpy((void*)patch_address+memIncrement, &codeval, 4);
							//DCFlushRange((void*)patch_address+memIncrement-4, 8);
							
							memIncrement += 4;
							++patch_count;
						}
					}
					if (strncasecmp("triArcade", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 9)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// triArcade allows recycling the triforce setting to enable patches,
							// this way there's no need to add more settings support to ext loaders
							if(codeval > 0 && !(ncfg->Config & NIN_CFG_ARCADE_MODE))
								goto end;
						}
					}
					if (strncasecmp("noLoadStub", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 10)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// this changes the stubhaxx name, allowing internal stub to load sysmenu
							// advantage, is that it will use burn-in reduction to blackout the screen
							// because the native blackout code tends to show garbage when loading sysmenu
							//if(codeval > 0 && *(vu32*)0xC0001804 == 0x53545542) { //stubhaxx
							if(codeval > 0) {
								//*(vu32*)0x93003438 = 1;
								//DCFlushRange((void *)0x93003438, 4);
								
								if (!FilePatchRoom(memIncrement, 8)) goto overflow;
								codeaddr = 0x13003438;
								codeval = 1;
								memcpy((void*)patch_address+memIncrement, &codeaddr, 4);
								memIncrement += 4;
								memcpy((void*)patch_address+memIncrement, &codeval, 4);
								memIncrement += 4;
								++patch_count;
							}
						}
					}
					if (strncasecmp("noVidpatch", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 10)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// quick remove all video patches
							if(codeval > 0) {
								ncfg->VideoScale = 0;
								ncfg->VideoOffset = 0;
								ncfg->Config &= ~NIN_CFG_FORCE_PROG;
								ncfg->VideoMode &= ~NIN_VID_FORCE;
								ncfg->VideoMode &= ~NIN_VID_FORCE_MASK;
								ncfg->VideoMode &= ~NIN_VID_MASK;
								ncfg->VideoMode |= NIN_VID_AUTO;
							}
						}
					}
					if (strncasecmp("noProgAsk", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 9)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// for emulated and real SRAM, prevents prog scan ask screen
							if(codeval > 0) {
								//ncfg->VideoMode &= ~NIN_VID_PROG;
								ncfg->SkipProgAsk = 1;
							}
						}
					}
					if (strncasecmp("iplJingle", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 9)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// 1=kid, 2=kabuki, 3 and higher = random
							if(codeval > 0) {
								jingle = codeval;
								if(codeval > 2)
									jingle = rand() % (2 + 1 - 0) + 0;
							} else
								jingle = 0;
						}
					}
					if (strncasecmp("noTrapFilter", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 12)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// not much use for this, but AGB emulator can use this to avoid some flicker
							// because deflicker or 240p is not available
							if(codeval > 0) {
								VIDEO_SetTrapFilter(0);
							}
						}
					}
					if (strncasecmp("volume", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 6)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// Ultimate Spider-Man has very low volume
							if(codeval > 0 && codeval < 0x100) {
								VIWriteI2CRegister8(0x71, codeval);
								VIWriteI2CRegister8(0x72, codeval);
							}
						}
					}
					if (strncasecmp("ccDirect", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 8)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							// Direct button mapping, less confusing
							if(codeval > 0) {
								//set mem2 bool
								*CCdirect = 1;
								DCFlushRange((void*)CCdirect, 0x4);
							}
						}
					}
					if (strncasecmp("wiiChan", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 7)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							vu32* wiiController = (vu32*)0x932F0090; // wiimote controller bool
							vu32* wiiOverride = (vu32*)0x932F0094;
							vu32* wiiChan = (vu32*)0x932F0098; // wiimote channel to use
							
							// 0 = auto slot assign
							if(codeval == 0) {
								*wiiController = 1;
							} else if(codeval < 5) {
								*wiiController = 1; // prefer wiimote to connect
								*wiiOverride = 1; // but also override port 1 if a gc controller is inserted
								*wiiChan = codeval; // and use codeval as the slot number!
								*wiiChan -= 1;
							}
							DCFlushRange((void*)0x932F0090, 0xC);
						}
					}
					if (strncasecmp("mcdDelay", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 8)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x ", (unsigned int *)&codeval);
						if (ret == 1)
						{
							//override mcd access delay
							//devo has no delay, but a few official titles
							//can't handle it correctly such as JPN Zelda Wind Waker
							
							//for most titles no delay should work
							//0:no delay
							ncfg->CardDelay = codeval;
						}
					}
					if (strncasecmp("writePlaylog", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 12)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x , %21s , %21s", (unsigned int *)&codeval,
																		nameStr1, nameStr2);
						if (ret == 3)
						{
							if(codeval != 0)
								ncfg->SkipPlaylog = 0;
							
							int chr1 = 0;
							int chr2 = 0;
							
							//fix spaces 1
							for(chr1 = 0; chr1 < (sizeof(nameStr1)-1); chr1++) {
								if(nameStr1[chr1] == 0x5F) // _
									nameStr1[chr1] = 0x20;
							}
							if(nameStr1[0] != 0x30 && nameStr1[1] != 0) {
								for(chr1 = 0; chr1 < (sizeof(nameStr1)-1); chr1++) {
									playlog_name[chr1] = nameStr1[chr1];
									if(playlog_name[chr1] == 0)
										break;
								}
								if(chr1 > 1)
									useCustom = 1;
							}
							
							//fix spaces 2
							for(chr2 = 0; chr2 < (sizeof(nameStr2)-1); chr2++) {
								if(nameStr2[chr2] == 0x5F) // _
									nameStr2[chr2] = 0x20;
							}
							
							if(nameStr2[0] != 0x30 && nameStr2[1] != 0 && useCustom) {
								//shouldn't use linebreaks because it tracks the number of characters
							/*	if(playlog_name[chr1] == 0) {
									playlog_name[chr1] = 0x0A;
									++chr1;
								}*/
								
								//pad line 1 null space with space (devo behavior)
								//however official VC for A Link to the Past uses 00
							//	for(chr1 = chr1; chr1 < 0x15; ++chr1)
							//		playlog_name[chr1] = 0x20;
								
								for(chr2 = 0; chr2 < (sizeof(nameStr2)-1); chr2++) {
									//playlog_name[chr1 + chr2] = nameStr2[chr2];
									playlog_name[0x15 + chr2] = nameStr2[chr2];
									if(nameStr2[chr2] == 0)
										break;
								}
							}
						}
					}
					if (strncasecmp("hexPlaylog", parsebuffer, strlen(parsebuffer)) == 0 && strlen(parsebuffer) == 10)
					{
						ret = sscanf((char *)tempgameconf + i, "( %x , %x , %x , %x , %x , %x , %x , %x , %x , %x , %x",
										(unsigned int *)&codeval, (unsigned int *)&n1, (unsigned int *)&n2, (unsigned int *)&n3,
										(unsigned int *)&n4, (unsigned int *)&n5, (unsigned int *)&n6, (unsigned int *)&n7,
										(unsigned int *)&n8, (unsigned int *)&n9, (unsigned int *)&n10);
						if (ret == 11)
						{
							if(codeval != 0)
								ncfg->SkipPlaylog = 0; //prevents any writing to play_rec.dat
							
							if(n1 != 0) {
								useCustom = 1;
								
								//gonna do it the hard way
								
								ConvertName(&playlog_name[0], 0,   n1);
								ConvertName(&playlog_name[0], 4,   n2);
								ConvertName(&playlog_name[0], 8,   n3);
								ConvertName(&playlog_name[0], 12,  n4);
								ConvertName(&playlog_name[0], 16,  n5);
								ConvertName(&playlog_name[0], 20,  n6);
								ConvertName(&playlog_name[0], 24,  n7);
								ConvertName(&playlog_name[0], 28,  n8);
								ConvertName(&playlog_name[0], 32,  n9);
								ConvertName(&playlog_name[0], 36, n10);
							}
						}
					}
				}
				if (tempgameconf[i] != ':')
				{
					while ((i != tempgameconfsize) && (tempgameconf[i] != 10 && tempgameconf[i] != 13))
						i++;
					if (i != tempgameconfsize)
						i++;
				}
			}
			if (i != tempgameconfsize)
				while ((tempgameconf[i] != 10 && tempgameconf[i] != 13) && (i != 0))
					i--;
		}
	}

goto end;

end:
	if(patch_count) {
		//gotta be careful the global patch.txt doesn't break the current code list
		*patch_cntAddr = patch_count;
		DCFlushRange((void *)NIN_MEM2_FILE_PATCH_PPC_BASE, sizeof(u32));
		
		DCFlushRange((void *)(NIN_MEM2_FILE_PATCH_PPC_BASE + sizeof(u32)), patch_count*8);
		
	/*	PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*20, "PATCHED: %d codes.", *patch_cntAddr);
		UpdateScreen();
		VIDEO_WaitVSync();
		usleep(500000); */
	}
	return true;

overflow:
	*patch_cntAddr = 0;
	DCFlushRange((void *)patch_cntAddr, sizeof(*patch_cntAddr));
	return false;
}
#endif

static const char *FilePatchError(const char *path, const char *reason, u32 limit)
{
	static char message[256];
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	gprintf("External patch %s: %s (limit %u bytes)\n", path, reason, limit);
	snprintf(message, sizeof(message),
		"%s: %s\n%.54s\nLimit: %u bytes (0x%X).\n"
		"Boot cancelled; returning to loader.", name, reason, path, limit, limit);
	return message;
}

static const char *LoadFilePatch(const char *path, bool text, u32 limit,
	bool *found)
{
	FIL file;
	FRESULT result;
	UINT read = 0;
	u32 size, i;
	u8 *buffer;
	const char *error = NULL;
	*found = false;
	result = f_open_char(&file, path, FA_READ | FA_OPEN_EXISTING);
	if (result == FR_NO_FILE || result == FR_NO_PATH)
		return NULL;
	if (result != FR_OK)
		return FilePatchError(path, "could not read file", limit);
	*found = true;
	if (file.obj.objsize > limit)
		error = "file too large";
	else if (!text && file.obj.objsize < sizeof(u32))
		error = "invalid patch header";
	if (error != NULL)
	{
		f_close(&file);
		return FilePatchError(path, error, limit);
	}
	size = (u32)file.obj.objsize;
	buffer = text ? memalign(32, size + 1) : (u8*)NIN_MEM2_FILE_PATCH_PPC_BASE;
	if (buffer == NULL)
	{
		f_close(&file);
		return FilePatchError(path, "not enough buffer memory", limit);
	}
	result = f_read(&file, buffer, size, &read);
	if (f_close(&file) != FR_OK || result != FR_OK || read != size)
		error = "could not read complete file";
	else if (text)
	{
		u32 length = 0;
		for (i = 0; i < size; ++i)
			if (buffer[i] >= 9 && buffer[i] <= 126)
				buffer[length++] = buffer[i];
		// The legacy scanner uses sscanf, including on the final line.
		buffer[length] = 0;
		if (length && !app_loadgameconfig(buffer, length))
		{
			error = "generated patches exceed capacity";
			limit = NIN_MEM2_FILE_PATCH_SIZE;
		}
	}
	else
	{
		u32 count = *(u32*)buffer;
		if (count > (size - sizeof(u32)) / 8)
			error = "invalid patch record count";
		else
		{
			for (i = 0; i < count; ++i)
				if (((u32*)buffer)[1 + i * 2] & 1u)
					if (++i >= count)
					{
						error = "incomplete conditional patch";
						break;
					}
			if (error == NULL)
				DCFlushRange(buffer, size);
		}
	}
	if (text)
		free(buffer);
	return error ? FilePatchError(path, error, limit) : NULL;
}

static const char *SetFilePatches(void)
{
	vu32 *count = (vu32*)NIN_MEM2_FILE_PATCH_PPC_BASE;
	char path[260];
	const char *error = NULL;
	bool found = false;
	*count = 0;
	patchOnce = false;
	DCFlushRange((void*)count, sizeof(*count));

	if (BuildSiblingPath(path, sizeof(path), ncfg->GamePath, "patch.bin"))
		error = LoadFilePatch(path, false, NIN_MEM2_FILE_PATCH_SIZE, &found);
	if (!error && !found &&
		BuildSiblingPath(path, sizeof(path), ncfg->GamePath, "patch.txt"))
		error = LoadFilePatch(path, true, NIN_MEM2_FILE_PATCH_SIZE, &found);
	if (!error && BuildDevicePath(path, sizeof(path), "/apps/gc_devo/patch.txt", ""))
		error = LoadFilePatch(path, true, 1024u * 1024u - 1u, &found);
	if (error)
	{
		*count = 0;
		DCFlushRange((void*)count, sizeof(*count));
	}
	return error;
}

void SMC_ROM(void)
{
	char cheatPath[260];
	FIL f;

	if(strncmp((const char *)patchID, "GSOE", 4))
		return;
	*(u32*)0x91200000 = 0;
	if (!BuildSiblingPath(cheatPath, sizeof(cheatPath), ncfg->GamePath,
		"rom.bin"))
		return;
	if( f_open_char( &f, cheatPath, FA_READ|FA_OPEN_EXISTING ) == FR_OK )
	{
		if( f.obj.objsize > 4*1024*1024 )
		{
			;//dbgprintf("Patch:File is too large, can't be larger than 4 MB!\r\n");
		}
		else
		{
			void *patchbuf = (void*)0x91200010;
			UINT read;
			FRESULT result = f_read(&f, patchbuf, (UINT)f.obj.objsize,
				&read);
			if (result == FR_OK && read == (UINT)f.obj.objsize)
			{
				*(u32*)0x91200000 = read;
				DCFlushRange((void*)0x91200000, 0x10 + read);
			}
		}
		f_close( &f );
	}
}

static const char SMC_TITLES[14][16] =
{
	"meanbean.bin",
	"flicky.bin",
	"bluesphere.bin",
	"ksonic2.bin",
	"sonic3k.bin",
	"ristar.bin",
	"sonic1.bin",
	"sonic2.bin",
	"sonic3.bin",
	"sonic3d.bin",
	"spinball.bin",
	"sandk.bin",
	"sonic1j.bin", //unused by game
	"sonic1u.bin"
};

void SMC_ScanROM(u8 title)
{
	char cheatPath[260];
	FIL f;

	if(strncmp((const char *)patchID, "GSOE", 4))
		return;
	if (title >= sizeof(SMC_TITLES) / sizeof(SMC_TITLES[0]))
		return;
	
	vu32* patch_cntAddr = (vu32*)NIN_MEM2_FILE_PATCH_PPC_BASE; //amount of writes
	
	if(title < 1) {
		vu32* patch_1 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x04u);
		vu32* patch_2 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x08u);
		*patch_1 = 0x002AF0EC; //this is breaking mcd... why?
	//	*patch_1 = 0x012000FC; //dummy write just to pad the codes below
		*patch_2 = 0x00600000;
		
		*patch_cntAddr += 1;
	}
	
	if (!BuildSiblingPath(cheatPath, sizeof(cheatPath), ncfg->GamePath,
		SMC_TITLES[title]))
		return;
	if( f_open_char( &f, cheatPath, FA_READ|FA_OPEN_EXISTING ) == FR_OK )
	{
		if( f.obj.objsize > 4*1024*1024 )
		{
			;//dbgprintf("Patch:File is too large, can't be larger than 4 MB!\r\n");
		}
		else
		{
			//*(u32*)0x91200000 = f.obj.objsize;
			//found ROM, record file sizes in unused MEM1
				
				//these need to bve converted into mem2 patches
			//	vu32* patch_1 = (vu32*)(0x802AF0D0 + (title*4));
			//	*patch_1 = f.obj.objsize;
				
				// now we need to make the title ristar
			//	vu32* patch_2 = (vu32*)(0x80254CA8 + (title*8));
			//	*patch_2 = 0x802288CC;
				
				
				vu32* patch_1 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x0Cu + (multAddr * 0x10)); //addr
				vu32* patch_2 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x10u + (multAddr * 0x10)); //val
				vu32* patch_3 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x14u + (multAddr * 0x10));
				vu32* patch_4 = (vu32*)(NIN_MEM2_FILE_PATCH_PPC_BASE + 0x18u + (multAddr * 0x10));
				
				*patch_1 = 0x002AF0C4 + (title*4);
				*patch_2 = f.obj.objsize;
				*patch_3 = 0x00254CA8 + (title*8);
				*patch_4 = 0x802288CC; //confusing isn't it?
				
				*patch_cntAddr += 2;
				++multAddr;
			//}
		}
		f_close( &f );
	}
}

static unsigned char ESBootPatch[] =
{
    0x48, 0x03, 0x49, 0x04, 0x47, 0x78, 0x46, 0xC0, 0xE6, 0x00, 0x08, 0x70, 0xE1, 0x2F, 0xFF, 0x1E, 
    0x10, 0x10, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x25,
};
/*static const unsigned char AHBAccessPattern[] =
{
	0x68, 0x5B, 0x22, 0xEC, 0x00, 0x52, 0x18, 0x9B, 0x68, 0x1B, 0x46, 0x98, 0x07, 0xDB,
};
static const unsigned char AHBAccessPatch[] =
{
	0x68, 0x5B, 0x22, 0xEC, 0x00, 0x52, 0x18, 0x9B, 0x23, 0x01, 0x46, 0x98, 0x07, 0xDB,
};*/
static const unsigned char FSAccessPattern[] =
{
    0x9B, 0x05, 0x40, 0x03, 0x99, 0x05, 0x42, 0x8B, 
};
static const unsigned char FSAccessPatch[] =
{
    0x9B, 0x05, 0x40, 0x03, 0x1C, 0x0B, 0x42, 0x8B, 
};

// Forbid the use of MEM2 through malloc
u32 MALLOC_MEM2 = 0;

s32 __IOS_LoadStartupIOS(void)
{
	int res;

	res = __ES_Init();
	if(res < 0)
		return res;

	return 0;
}

// Storage devices. (defined in global.c)
// 0 == SD, 1 == USB
extern FATFS *devices[2];

vu32 KernelLoaded = 0;
u32 entrypoint = 0;
char launch_dir[MAXPATHLEN] = {0};
extern void __exception_closeall();
static u8 loader_stub[0x1800]; //save internally to prevent overwriting
static ioctlv IOCTL_Buf ALIGNED(32);
static const char NIN_BUILD_STRING[] ALIGNED(32) = NIN_VERSION_STRING; // Version detection string used by nintendont launchers "$$Version:x.xxx"

bool isWiiVC = false;
bool wiiVCInternal = false;

static const WCHAR *primaryDevice;
void changeToDefaultDrive()
{
	f_chdrive(primaryDevice);
	f_chdir_char("/");
}

/**
 * Mount one device if it is not already mounted, making it the default drive
 * if it is the first one up.
 * @return True if the device is mounted afterwards.
 */
static bool MountDeviceOnce(int dev)
{
	const WCHAR *devNameFF;

	//only SD exists on Wii VC
	if (dev == DEV_USB && isWiiVC)
		return false;
	if (devices[dev])
		return true;

	devNameFF = MountDevice(dev);
	if (devNameFF == NULL)
		return false;

	if (primaryDevice == NULL)
	{
		primaryDevice = devNameFF;
		changeToDefaultDrive();
	}
	return true;
}

// The device the launcher was run from, i.e. the one UseSD currently names.
static bool MountLauncherDevice(void)
{
	return MountDeviceOnce(UseSD ? DEV_SD : DEV_USB);
}

static bool PreloadLauncherTheme(void)
{
	const int dev = UseSD ? DEV_SD : DEV_USB;
	bool loaded = false;

	if (dev == DEV_USB && isWiiVC)
		return false;
	// A cold USB device may need patched IOS; retry later without a boot delay.
	if (MountDeviceWithTimeout(dev, 0) != NULL)
    {
        if (SusamuneMusicLoad(GetRootDevice()))
        {
            SusamuneMusicInit();
            SusamuneMusicStart();
        }
        loaded = SusamuneThemeLoad(GetRootDevice(), &background);
    }
	// Keep the decoded texture, but never carry storage handles across IOS.
	UnmountDevice(dev);
	return loaded;
}

static bool ReadPlaylogBytes(FIL *image, FSIZE_t offset, void *out, UINT size)
{
	const FSIZE_t imageSize = f_size(image);
	UINT read = 0;
	return offset <= imageSize && size <= imageSize - offset &&
		f_lseek(image, offset) == FR_OK &&
		f_read(image, out, size, &read) == FR_OK && read == size;
}

static u32 PlaylogDiscWord(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static void ReadIsoPlaylogTitle(FIL *image, const u8 *header)
{
	static const char bannerName[] = "opening.bnr";
	u8 entry[12], title[0x20];
	char name[sizeof(bannerName)], magic[4];
	const FSIZE_t imageSize = f_size(image);
	const u32 fstOffset = PlaylogDiscWord(header + 0x424);
	const u32 fstSize = PlaylogDiscWord(header + 0x428);
	u32 count, tableSize, namesSize, index, visited;

	memcpy(playlog_name, header + 0x20, sizeof(playlog_name) - 1);
	playlog_name[sizeof(playlog_name) - 1] = 0;
	if (fstOffset < 0x440u || fstOffset > imageSize || fstSize < sizeof(entry) ||
		fstSize > imageSize - fstOffset ||
		!ReadPlaylogBytes(image, fstOffset, entry, sizeof(entry)) || entry[0] != 1)
		return;
	count = PlaylogDiscWord(entry + 8);
	if (!count || count > fstSize / sizeof(entry))
		return;
	tableSize = count * sizeof(entry);
	namesSize = fstSize - tableSize;

	// opening.bnr belongs at the disc root. Skip subtrees and bound optional I/O.
	for (index = 1, visited = 0; index < count && visited < 128; ++visited)
	{
		u32 nameOffset, offset, size;
		const FSIZE_t at = (FSIZE_t)fstOffset + index * sizeof(entry);
		if (!ReadPlaylogBytes(image, at, entry, sizeof(entry)))
			return;
		if (entry[0] == 1)
		{
			const u32 end = PlaylogDiscWord(entry + 8);
			if (end <= index || end > count)
				return;
			index = end;
			continue;
		}
		++index;
		nameOffset = PlaylogDiscWord(entry) & 0xffffffu;
		if (entry[0] || nameOffset > namesSize || sizeof(name) > namesSize - nameOffset)
			continue;
		if (!ReadPlaylogBytes(image, (FSIZE_t)fstOffset + tableSize + nameOffset,
			name, sizeof(name)))
			return;
		if (memcmp(name, bannerName, sizeof(name)))
			continue;

		offset = PlaylogDiscWord(entry + 4);
		size = PlaylogDiscWord(entry + 8);
		if (size < 0x1820u + sizeof(title) || offset > imageSize ||
			size > imageSize - offset ||
			!ReadPlaylogBytes(image, offset, magic, sizeof(magic)) ||
			(memcmp(magic, "BNR1", sizeof(magic)) && memcmp(magic, "BNR2", sizeof(magic))) ||
			!ReadPlaylogBytes(image, (FSIZE_t)offset + 0x1820u, title, sizeof(title)))
			return;
		memset(playlog_name, 0, sizeof(playlog_name));
		memcpy(playlog_name, title, sizeof(title));
		return;
	}
}

/**
 * Get multi-game and region code information.
 * @param CurDICMD	[in] DI command. (0 == disc image, DIP_CMD_NORMAL == GameCube disc, DIP_CMD_DVDR == DVD-R)
 * @param ISOShift	[out,opt] ISO Shift. (34-bit rshifted byte offset)
 * @param BI2region	[out,opt] bi2.bin region code.
 * @param discRevision [out] Selected disc header revision.
 * @return 0 on success; non-zero on error.
 */
static u32 CheckForMultiGameAndRegion(u32 CurDICMD, u32 *ISOShift, u32 *BI2region, u8 *discRevision)
{
	char GamePath[260];
	*discRevision = 0xff;

	// Re-read the disc header to get the full ID6.
	u8 *MultiHdr = memalign(32, 0x800);

	FIL f;
	UINT read;
	FRESULT fres = FR_DISK_ERR;
	if (MultiHdr == NULL)
		return 1;

	if(CurDICMD)
		ReadRealDisc(MultiHdr, 0, 0x800, CurDICMD);
	else if (IsSupportedFileExt(ncfg->GamePath) || wiiVCInternal)
	{
		if(wiiVCInternal)
		{
			if(WDVD_FST_OpenDisc(0) != 0)
			{
				// Error opening the file.
				free(MultiHdr);
				return 1;
			}
		}
		else
		{
			if (!BuildDevicePath(GamePath, sizeof(GamePath),
				ncfg->GamePath, ""))
			{
				free(MultiHdr);
				return 1;
			}
			fres = f_open_char(&f, GamePath, FA_READ|FA_OPEN_EXISTING);
			if (fres != FR_OK)
			{
				// Error opening the file.
				free(MultiHdr);
				return 1;
			}
		}
		if(wiiVCInternal)
			read = WDVD_FST_Read(MultiHdr, 0x800);
		else if (f_read(&f, MultiHdr, 0x800, &read) != FR_OK)
			read = 0;
		if (read != 0x800)
		{
			// Error reading from the file.
			if(wiiVCInternal)
				WDVD_FST_Close();
			else
				f_close(&f);
			free(MultiHdr);
			return 2;
		}

		// For patch.txt
		memcpy(patchID, MultiHdr, 6);

		// So autoboot doesn't require providing ID
		if(ncfg->Config & NIN_CFG_AUTO_BOOT)
			memcpy(&ncfg->GameID, MultiHdr, 4);

		// Check for CISO magic with 2 MB block size.
		// NOTE: CISO block size is little-endian.
		static const uint8_t CISO_MAGIC[8] = {'C','I','S','O',0x00,0x00,0x20,0x00};
		if (!memcmp(MultiHdr, CISO_MAGIC, sizeof(CISO_MAGIC)) && !IsGCGame(MultiHdr))
		{
			// CISO magic is present, and GCN magic isn't.
			// This is most likely a CISO image.

			// CISO+MultiGame is not supported, so read the
			// BI2.bin region code if requested and then return.
			int ret = 0;
			/* Revision belongs to the embedded disc, not the CISO header. */
			if (wiiVCInternal) {
				WDVD_FST_LSeek(0x8000);
				read = WDVD_FST_Read(wdvdTmpBuf, sizeof(patchID));
				memcpy(patchID, wdvdTmpBuf, sizeof(patchID));
			} else {
				read = 0;
				if (f_lseek(&f, 0x8000) != FR_OK ||
					f_read(&f, patchID, sizeof(patchID), &read) != FR_OK) read = 0;
			}
			if (read != sizeof(patchID)) ret = 2;
			else {
				*discRevision = patchID[7];
				memcpy(&ncfg->GameID, patchID, 4);
			}
			if (ISOShift)
				*ISOShift = 0;
			if (BI2region)
			{
				if(wiiVCInternal)
				{
					WDVD_FST_LSeek(0x8458);
					read = WDVD_FST_Read(wdvdTmpBuf, sizeof(*BI2region));
					memcpy(BI2region, wdvdTmpBuf, sizeof(*BI2region));
				}
				else
				{
					f_lseek(&f, 0x8458);
					f_read(&f, BI2region, sizeof(*BI2region), &read);
				}
				if (read != sizeof(*BI2region))
				{
					// Error reading from the file.
					ret = 3;
				}
			}
			if(wiiVCInternal)
				WDVD_FST_Close();
			else
				f_close(&f);
			free(MultiHdr);
			return ret;
		}
	}
	else
	{
		// Extracted FST format.
		// Multi-game isn't supported.
		if (ISOShift)
			*ISOShift = 0;
		if (!BI2region)
		{
			free(MultiHdr);
			return 0;
		}

		// Get the bi2.bin region code.
		if (!BuildDevicePath(GamePath, sizeof(GamePath), ncfg->GamePath,
			"sys/bi2.bin"))
		{
			free(MultiHdr);
			return 4;
		}
		fres = f_open_char(&f, GamePath, FA_READ|FA_OPEN_EXISTING);
		if (fres != FR_OK)
		{
			// Error opening bi2.bin.
			free(MultiHdr);
			return 4;
		}

		// bi2.bin is normally 8 KB, but we only need
		// the first 48 bytes.
		f_read(&f, MultiHdr, 48, &read);
		f_close(&f);
		if (read != 48)
		{
			// Could not read bi2.bin.
			free(MultiHdr);
			return 5;
		}

		// Get the internal title from boot.bin
		if (!BuildDevicePath(GamePath, sizeof(GamePath), ncfg->GamePath,
			"sys/boot.bin"))
		{
			free(MultiHdr);
			return 4;
		}
		fres = f_open_char(&f, GamePath, FA_READ|FA_OPEN_EXISTING);
		if (fres != FR_OK)
		{
			// Error opening boot.bin.
			free(MultiHdr);
			return 4;
		}
		
		// For patch.txt
		fres = f_read(&f, patchID, sizeof(patchID), &read);
		if (fres != FR_OK || read != sizeof(patchID)) {
			f_close(&f);
			free(MultiHdr);
			return 5;
		}
		*discRevision = patchID[7];
		memcpy(&ncfg->GameID, patchID, 4);
		
		f_lseek(&f, 0x20);
		f_read(&f, playlog_name, 0x2A, &read);
		f_close(&f);
		if (read != 0x2A)
		{
			// Could not read boot.bin.
			free(MultiHdr);
			return 5;
		}

		// BI2.bin is at 0x440.
		// Region code is at 0x458. (0x18 within BI2.bin.)
		*BI2region = *(u32*)(&MultiHdr[0x18]);
		free(MultiHdr);
		return 0;
	}

	if (!IsMultiGameDisc((const char*)MultiHdr))
	{
		if (!CurDICMD && !wiiVCInternal)
			ReadIsoPlaylogTitle(&f, MultiHdr);
		*discRevision = MultiHdr[7];
		memcpy(&ncfg->GameID, MultiHdr, 4);
		// Not a multi-game disc.
		if (!CurDICMD)
		{
			// Close the disc image file.
			if(wiiVCInternal)
				WDVD_FST_Close();
			else
				f_close(&f);
		}

		if (BI2region)
		{
			// BI2.bin is at 0x440.
			// Region code is at 0x458.
			*BI2region = *(u32*)(&MultiHdr[0x458]);
		}

		free(MultiHdr);
		return 0;
	}

	// Up to 15 games are supported.
	// In theory, the format supports up to 48 games, but
	// you'll run into the DVD size limit way before you
	// ever reach that limit.
	u32 i = 0;
	u32 gamecount = 0;
	u32 Offsets[15]; // 34-bit, rshifted by 2
	u32 BI2region_codes[15];
	gameinfo gi[15];
	char gameNames[15][66];

	// Games must be aligned to 4-byte boundaries, since
	// we're using 34-bit rsh2 (Wii) offsets.
	u8 gameIsUnaligned[15];
	memset(gameIsUnaligned, 0, sizeof(gameIsUnaligned));

	// GCOPDV(D9) uses Wii-style 34-bit shifted addresses.
	// FIXME: Needs 64-bit offsets.
	const u32 *hdr32 = (const u32*)MultiHdr;
	bool IsShifted = (hdr32[1] == 0x44564439);
	u32 candidateCount = 0;
	for (i = 0x10; i < 0x40 && candidateCount < 15; i++)
	{
		if (hdr32[i] > 0)
			Offsets[candidateCount++] = hdr32[i];
	}

	// The offset table is captured, so its buffer can hold each game header.
	u8 *GameHdr = MultiHdr;
	for (i = 0; i < candidateCount; i++)
	{
		const u32 TmpOffset = Offsets[i];
		u64 RealOffset;
		if (IsShifted)
		{
			// Disc uses 34-bit shifted offsets.
			Offsets[gamecount] = TmpOffset;
			RealOffset = (u64)TmpOffset << 2;
		}
		else
		{
			// Disc uses 32-bit unshifted offsets.
			// If the value isn't a multiple of 4, it's unusable.
			// TODO: Fix this, or will this "never" happen?
			gameIsUnaligned[gamecount] = !!(TmpOffset & 3);
			Offsets[gamecount] = TmpOffset >> 2;
			RealOffset = TmpOffset;
		}

		if(CurDICMD)
			ReadRealDisc(GameHdr, RealOffset, 0x800, CurDICMD);
		else
		{
			if(wiiVCInternal)
			{
				WDVD_FST_LSeek(RealOffset);
				read = WDVD_FST_Read(GameHdr, 0x800);
			}
			else
			{
				f_lseek(&f, RealOffset);
				f_read(&f, GameHdr, 0x800, &read);
			}
			if (read != 0x800)
			{
				if(wiiVCInternal)
					WDVD_FST_Close();
				else
					f_close(&f);
				free(MultiHdr);
				return 2;
			}
		}

		// BI2.bin is at 0x440; its region code is at 0x458.
		BI2region_codes[gamecount] = *(u32*)(&GameHdr[0x458]);

		memcpy(gi[gamecount].ID, GameHdr, 6);
		gi[gamecount].Revision = GameHdr[0x07];
		gi[gamecount].Flags = 0;
		memcpy(gameNames[gamecount], &GameHdr[0x20], 65);
		gameNames[gamecount][65] = 0;
		gi[gamecount].Name = gameNames[gamecount];
		gi[gamecount].Path = NULL;
		gamecount++;
	}

	free(MultiHdr);
	if (!CurDICMD)
	{
		if(wiiVCInternal)
			WDVD_FST_Close();
		else
			f_close(&f);
	}
	if (gamecount == 0)
		return 6;

	// TODO: Share code with menu.c.
	bool redraw = true;
	ClearScreen();
	u32 PosX = 0;
	u32 UpHeld = 0, DownHeld = 0;
	while (true)
	{
		VIDEO_WaitVSync();
		FPAD_Update();
		if( FPAD_OK(0) )
		{
			// TODO: Fix support for unaligned games?
			if (!gameIsUnaligned[PosX])
				break;
		}

		if( (FPAD_Down(1)) )
		{
			if(DownHeld == 0 || DownHeld > 10)
			{
				PosX++;
				if(PosX == gamecount) PosX = 0;
				redraw = true;
			}
			DownHeld++;
		}
		else
		{
			DownHeld = 0;
		}

		if( (FPAD_Up(1)) )
		{
			if(UpHeld == 0 || UpHeld > 10)
			{
				if(PosX == 0) PosX = gamecount;
				PosX--;
				redraw = true;
			}
			UpHeld++;
		}
		else
		{
			UpHeld = 0;
		}

		// TODO: Home = Go Back?

		if( redraw )
		{
			PrintInfo();
			PrintButtonActions(NULL, "Select", NULL, NULL);
			static const int subheader_x = (640 - (40*10)) / 2;
			PrintFormat(DEFAULT_SIZE, BLACK, subheader_x, MENU_POS_Y + 20*3,
				    "Select a game from this multi-game disc:");
			for (i = 0; i < gamecount; ++i)
			{
				const u32 color = gameIsUnaligned[i] ? MAROON : BLACK;
				PrintFormat(DEFAULT_SIZE, color, MENU_POS_X, MENU_POS_Y + 20*4 + i * 20, "%50.50s [%.6s]%s", 
					    gi[i].Name, gi[i].ID, i == PosX ? ARROW_LEFT : " " );
			}
			GRRLIB_Render();
			Screenshot();
			ClearScreen();
			redraw = false;
		}
	}

	// Set the ISOShift and BI2region values.
	if (ISOShift)
	{
		*ISOShift = Offsets[PosX];
	}
	if (BI2region)
	{
		*BI2region = BI2region_codes[PosX];
	}

	// Save the Game ID.
	memcpy(&ncfg->GameID, gi[PosX].ID, 4);
	*discRevision = gi[PosX].Revision;
	return 0;
}

static char dev_es[] ATTRIBUTE_ALIGN(32) = "/dev/es";

extern vu32 FoundVersion;
int main(int argc, char **argv)
{
	size_t launchDirLength;
	char *first_slash;

	// Exit after 10 seconds if there is an error
	__exception_setreload(10);
//	u64 timeout = 0;
	CheckForGecko();
	DCInvalidateRange(loader_stub, 0x1800);
	memcpy(loader_stub, (void*)0x80001800, 0x1800);
	RAMInit();
	MoonshineGhostMemoryInvalidate();
	// Command-line configuration is gone: susamune.ini is the only place
	// launcher settings live, and a second way to set them was a second
	// source of truth. argv[0] is still read further down for launch_dir,
	// which is how mod_<region>.bin is found next to boot.dol.
	memset((void*)ncfg, 0, sizeof(NIN_CFG));
	ncfg->Magicbytes = 0x01070CF6;
	ncfg->Version = NIN_CFG_VERSION;
	ncfg->MaxPads = NIN_CFG_MAXPAD;
	ncfg->VideoMode |= NIN_VID_AUTO;
	ncfg->Config |= NIN_CFG_ARCADE_MODE;
	// NIN_CFG_AUTO_BOOT is deliberately never set: it is what suppresses the
	// menu, and the menu is the whole interface now. The branch below is kept
	// so a "hold a button at startup to get back into the GUI" boot is a small
	// change rather than a resurrection.
	if(argc > 0 && argv != NULL && argv[0] != NULL)
	{
		first_slash = strrchr(argv[0], '/');
		if (first_slash != NULL)
		{
			launchDirLength = (size_t)(first_slash - argv[0]) + 1u;
			if (launchDirLength >= sizeof(launch_dir))
				launchDirLength = sizeof(launch_dir) - 1u;
			memcpy(launch_dir, argv[0], launchDirLength);
			launch_dir[launchDirLength] = '\0';
		}
	}
	gprintf("launch_dir = %s\r\n", launch_dir);

	//Meh, doesnt do anything anymore anyways
	//STM_RegisterEventHandler(HandleSTMEvent);

	Initialise();

	//for BT.c
	CONF_GetPadDevices((conf_pads*)0x932C0000);
	DCFlushRange((void*)0x932C0000, sizeof(conf_pads));
	*(vu32*)0x932C0490 = CONF_GetIRSensitivity();
	*(vu32*)0x932C0494 = CONF_GetSensorBarPosition();
	DCFlushRange((void*)0x932C0490, 8);

	WiiDRC_Init();
	isWiiVC = WiiDRC_Inited();
	if(isWiiVC)
	{
		//Clear out stubs to make it (hopefully) reboot properly
		memset(loader_stub, 0, 0x1800);
		memset((void*)0x80001800, 0, 0x1800);
		DCStoreRange((void*)0x80001800, 0x1800);
	}

	UseSD = (strncmp(launch_dir, "usb:", 4) != 0);
	bool themeLoaded = PreloadLauncherTheme();
	MoonshineMem2AuditCapture(0);
	ShowMessageScreen("Starting Moonshine...");
	s32 fd;

	/* Wii VC fw.img is pre-patched but Wii/vWii isnt, so we
		still have to reload IOS on those with a patched kernel */
	if(!isWiiVC)
	{
		UnmountDevice(DEV_SD);
		UnmountDevice(DEV_USB);
		primaryDevice = NULL;

		// Preparing IOS58 Kernel...
		ShowMessageScreen("Preparing IOS58 Kernel...");

		u32 u;
		//Disables MEMPROT for patches
		write16(MEM_PROT, 0);
		//Patches FS access
		for( u = 0x93A00000; u < 0x94000000; u+=2 )
		{
			if( memcmp( (void*)(u), FSAccessPattern, sizeof(FSAccessPattern) ) == 0 )
			{
				//gprintf("FSAccessPatch:%08X\r\n", u );
				memcpy( (void*)u, FSAccessPatch, sizeof(FSAccessPatch) );
				DCFlushRange((void*)u, sizeof(FSAccessPatch));
				break;
			}
		}

		// Load and patch IOS58.
		if (LoadKernel() < 0)
		{
			// NOTE: Attempting to initialize controllers here causes a crash.
			// Hence, we can't wait for the user to press the HOME button, so
			// we'll just wait for a timeout instead.
			PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*20, "Returning to loader in 10 seconds.");
			UpdateScreen();
			VIDEO_WaitVSync();

			// Wait 10 seconds...
			usleep(10000000);

			// Return to the loader.
			ExitToLoader(1);
		}
		PatchKernel();
		u32 v = FoundVersion;
		//this ensures all IOS modules get loaded in ES on reload
		memcpy( ESBootPatch+0x14, &v, 4 );
		DCInvalidateRange( (void*)0x939F0348, sizeof(ESBootPatch) );
		memcpy( (void*)0x939F0348, ESBootPatch, sizeof(ESBootPatch) );
		DCFlushRange( (void*)0x939F0348, sizeof(ESBootPatch) );

		// Loading IOS58 Kernel...
		ShowMessageScreen("Loading IOS58 Kernel...");

		//libogc still has that, lets close it
		__ES_Close();
		fd = IOS_Open( dev_es, 0 );

		SusamuneMusicPause(true);
		raw_irq_handler_t irq_handler = BeforeIOSReload();
		IOS_IoctlvAsync( fd, 0x25, 0, 0, &IOCTL_Buf, NULL, NULL );
		sleep(1); //wait this time at least
		AfterIOSReload( irq_handler, v );
		//Disables MEMPROT for patches
		write16(MEM_PROT, 0);
	}
	//else if(*(vu16*)0xCD8005A0 != 0xCAFE)
	//{
		/* WiiVC seems to have some bug that without any fake IOS
		   reload makes it impossible to read HW regs on PPC 
		   and it seems to break some consoles to reload IOS */
	//	IOS_ReloadIOS(58);
	//}

	SusamuneMusicPause(true);
	MoonshineMem2AuditCapture(1);
	// Preparing Nintendont Kernel...
	ShowMessageScreen("Preparing Nintendont Kernel...");

	//inject nintendont thread
	unsigned int kernel_bin_size = 0;
	if (!unzip_data_into(kernel_zip, kernel_zip_size,
		(void*)NIN_MEM2_KERNEL_PPC_BASE, NIN_MEM2_KERNEL_IMAGE_SIZE,
		&kernel_bin_size))
	{
		ShowMessageScreen("Embedded Nintendont kernel is invalid.");
		ExitToLoader(1);
	}
	gprintf("Decompressed kernel.bin directly with %i bytes\r\n",
		kernel_bin_size);
	DCFlushRange((void*)NIN_MEM2_KERNEL_PPC_BASE, kernel_bin_size);
	//inject kernelboot
	memcpy((void*)0x92FFFE00,kernelboot_bin,kernelboot_bin_size);
	DCFlushRange((void*)0x92FFFE00,kernelboot_bin_size);
	//Loading Nintendont Kernel...
	ShowMessageScreen("Loading Nintendont Kernel...");
	//close in case this is wii vc
	__ES_Close();
	memset( STATUS, 0, 0x20 );
	DCFlushRange( STATUS, 0x20 );
	//make sure kernel doesnt reload
	*(vu32*)0x93003420 = 0;
	DCFlushRange((void*)0x93003420,0x20);
	//Set some important kernel regs
	*(vu32*)0x92FFFFC0 = isWiiVC; //cant be detected in IOS
	if(WiiDRC_Connected()) //used in PADReadGC.c
		*(vu32*)0x92FFFFC4 = (u32)WiiDRC_GetRawI2CAddr();
	else //will disable gamepad spot for player 1
		*(vu32*)0x92FFFFC4 = 0;
	DCFlushRange((void*)0x92FFFFC0,0x20);
	fd = IOS_Open( dev_es, 0 );
	IOS_IoctlvAsync(fd, 0x1F, 0, 0, &IOCTL_Buf, NULL, NULL);
	//Waiting for Nintendont...
	ShowMessageScreen("Waiting for Nintendont...");
	while(1)
	{
		DCInvalidateRange( STATUS, 0x20 );
		if((STATUS_LOADING > 0 || abs(STATUS_LOADING) > 1) && STATUS_LOADING < 20)
		{
			gprintf("Kernel sent signal\n");
			break;
		}
	}
	//Async Ioctlv done by now
	IOS_Close(fd);

	gprintf("Nintendont at your service!\r\n%s\r\n", NIN_BUILD_STRING);
	KernelLoaded = 1;
	SusamuneMusicPause(false);
	SusamuneMusicService();

	// Checking for storage devices...
	ShowMessageScreen("Checking storage devices...");

	// Mount the launcher's own device first and nothing else: susamune.ini is
	// there. The selected game's device is mounted on demand after reading it;
	// an unused USB device must not delay an all-SD launch.
	UseSD = (strncmp(launch_dir, "usb:", 4) != 0);
	if (MountLauncherDevice() == false)
	{
		// Whatever launch_dir said, that device is not there. Try the other.
		UseSD = !UseSD;
		MountLauncherDevice();
	}

	if (!devices[DEV_SD] && !devices[DEV_USB])
	{
		ClearScreen();
		gprintf("No FAT device found!\n");
		PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, 232, "No FAT device found!");
		ExitToLoader(1);
	}
	{
		FRESULT dataLayout = MoonshineDataPrepare(GetRootDevice());
		FRESULT themeDirectory;
		if (dataLayout != FR_OK)
		{
			char message[256];
			snprintf(message, sizeof(message), "Moonshine data upgrade stopped (%u).\n%s\n%.100s\nExisting data has been kept. Photograph this error.",
                    (unsigned int)dataLayout, MoonshineDataErrorOperation(), MoonshineDataErrorPath());
			ShowMessageScreen(message);
			ExitToLoader(1);
		}
		themeDirectory = SusamuneThemeEnsureDirectory(GetRootDevice());
		if (themeDirectory != FR_OK)
			gprintf("Moonshine: optional theme folder unavailable (%u)\n", (unsigned int)themeDirectory);
	}
	if (!themeLoaded)
		SusamuneThemeLoad(GetRootDevice(), &background);
	ShowMessageScreen("Loading settings...");

	// Initialize controllers.
	// FIXME: Initialize before storage devices.
	// Doing that right now causes usbstorage to fail...
	//if(!(ncfg->Config & NIN_CFG_AUTO_BOOT)) {
	FPAD_Init();
	FPAD_Update();
	
	s8 hoffset = 0;
	if (CONF_GetDisplayOffsetH(&hoffset) == 0)
		ncfg->SramOffset = hoffset;

	/* Read IPL Font before doing any patches. */
	LoadIplFonts();
	//gprintf("Font: 0x1AFF00 starts with %.4s, 0x1FCF00 with %.4s\n", (char*)0x93100000, (char*)0x93100000 + 0x4D000);

	// susamune.ini is the only launcher config; nincfg.bin is gone. The kernel
	// takes NIN_CFG through the MEM2 handoff, so the file was never anything
	// but loader-side persistence, and keeping it would have left a second
	// place the migrated options could disagree from.
	SusamuneIniLoad(GetRootDevice());
	SusamuneTextLoadLanguage(launch_dir);
	ReconfigVideo(rmode);

	// Can the ini be written back? Probe once so the menu can say so up front
	// rather than only failing when the user changes something.
	bool LauncherCanSave = SusamuneIniWritable(GetRootDevice());
	if (!SusamuneGhostEnsureDirectories(GetRootDevice()))
		gprintf("Susamune: ghost directories are unavailable\n");
	if (LauncherCanSave && SusamuneIniNeedsWrite())
	{
		// First run on this card: author [nintendont] so the keys are there to
		// be hand-edited, the way the mod does for its own sections.
		if (SusamuneIniSave(GetRootDevice()) != FR_OK)
			LauncherCanSave = false;
	}
	if (!LauncherCanSave && gIni.autoboot)
	{
		char warning[128];
		snprintf(warning, sizeof(warning),
			 "Warning: %s:/Moonshine data/moonshine.ini is not writable.\nSettings cannot be saved.",
			 GetRootDevice());
		ShowMessageScreen(warning);
		usleep(2500000);
	}

	bool progressive = (CONF_GetProgressiveScan() > 0) && VIDEO_HaveComponentCable();
	if(progressive) //important to prevent blackscreens
		ncfg->VideoMode |= NIN_VID_PROG;
	else
		ncfg->VideoMode &= ~NIN_VID_PROG;

	if(gIni.autoboot)
	{
		// B cancels an auto boot, following the button Nintendont's own
		// autoboot used. Poll for a moment rather than sampling once: the pads
		// have only just been initialised and the first SI poll may not have
		// landed yet.
		int poll;
		bool cancel = false;
		for (poll = 0; poll < 10 && !cancel; poll++)
		{
			FPAD_Update();
			cancel = FPAD_Cancel(1);
			usleep(20000);
		}

		if (!cancel)
		{
			if (SusamuneAutoBoot(GetRootDevice()))
				ncfg->Config |= NIN_CFG_AUTO_BOOT;
			// Otherwise fall through to the menu, which shows why.
		}
	}

	if(!(ncfg->Config & NIN_CFG_AUTO_BOOT))
	{
		SusamuneMusicInit();
		SusamuneMusicLoad(GetRootDevice());
		SusamuneMusicStart();
		if (SusamuneThemeWarning()[0] != '\0')
		{
			ShowMessageScreen(SusamuneThemeWarning());
			usleep(2500000);
		}
		if (SusamuneMusicWarning()[0] != '\0')
		{
			ShowMessageScreen(SusamuneMusicWarning());
			usleep(2500000);
		}
		SusamuneMenuRun(GetRootDevice(), LauncherCanSave);
	}
	else
	{
		gprintf("Autobooting:\"%s\"\r\n", ncfg->GamePath );
		PrintInfo();
		GRRLIB_Render();
		ClearScreen();
	}

//Init DI and set correct ID if needed
	u32 CurDICMD = 0;
	if( memcmp(ncfg->GamePath, "di", 3) == 0 )
	{
		ShowLoadingScreen();
		if(isWiiVC)
		{
			if(WDVD_Init() != 0)
				ShowMessageScreenAndExit("The Wii VC Disc could not be initialized!", 1);
			if(WDVD_OpenDataPartition() != 0)
				ShowMessageScreenAndExit("Found no Partition on Wii VC Disc!", 1);
			if(!WDVD_FST_Mount())
				ShowMessageScreenAndExit("Unable to open Partition on Wii VC Disc!", 1);
			if(WDVD_FST_OpenDisc(0) != 0)
				ShowMessageScreenAndExit("No game.iso on Wii VC Disc!", 1);
			u8 *DIBuf = memalign(32,0x800);
			if(WDVD_FST_Read(DIBuf, 0x800) != 0x800)
			{
				free(DIBuf);
				ShowMessageScreenAndExit("Cant read game.iso start!", 1);
			}
			if( IsGCGame(DIBuf) == false )
			{
				WDVD_FST_LSeek(0x8000);
				WDVD_FST_Read(DIBuf, 0x800);
				if( IsGCGame(DIBuf) == false )
				{
					free(DIBuf);
					ShowMessageScreenAndExit("game.iso is not a GC Disc!", 1);
				}
			}
			memcpy(&(ncfg->GameID), DIBuf, 4);
			free(DIBuf);
			WDVD_FST_Close();
			wiiVCInternal = true;
		}
		else
		{
			DI_UseCache(false);
			DI_Init();
			DI_Mount();
			while (DI_GetStatus() & DVD_INIT)
				usleep(20000);
			if(!(DI_GetStatus() & DVD_READY))
			{
				ShowMessageScreenAndExit("The Disc Drive could not be initialized!", 1);
			}
			DI_Close();

			u8 *DIBuf = memalign(32,0x800);
			memset(DIBuf, 0, 0x20);
			DCFlushRange(DIBuf, 0x20);
			CurDICMD = DIP_CMD_NORMAL;
			ReadRealDisc(DIBuf, 0, 0x20, CurDICMD);
			if( IsGCGame(DIBuf) == false )
			{
				memset(DIBuf, 0, 0x800);
				DCFlushRange(DIBuf, 0x800);
				CurDICMD = DIP_CMD_DVDR;
				ReadRealDisc(DIBuf, 0, 0x800, CurDICMD);
				if( IsGCGame(DIBuf) == false )
				{
					free(DIBuf);
					ShowMessageScreenAndExit("The Disc in the Drive is not a GC Disc!", 1);
				}
			}
			memcpy(&(ncfg->GameID), DIBuf, 4);
			free(DIBuf);
		}
	}

	// The disc image case was checked in the menu; a real disc only reports
	// its ID once DI is up, which has just happened.
	if( CurDICMD || wiiVCInternal )
	{
		if( !SusamuneCheckGameID(ncfg->GameID) )
		{
			char WrongDisc[160];
			snprintf(WrongDisc, sizeof(WrongDisc),
				 "Disc is %.4s, but %s is selected%s",
				 (const char*)&ncfg->GameID, SusamuneSelectedVersionName(),
				 // By this point DI is up and the menu is behind us, so an
				 // auto boot cannot be sent back to it -- name the way out.
				 gIni.autoboot ? ". Hold B at startup for the menu."
					       : " in the launcher.");
			ShowMessageScreenAndWaitForPower(WrongDisc);
		}
	}

	// Get multi-game and region code information.
	u32 ISOShift = 0;	// NOTE: This is a 34-bit shifted offset.
	u32 BI2region = 0;	// bi2.bin region code [TODO: Validate?]
	u8 discRevision;
	int ret = CheckForMultiGameAndRegion(CurDICMD, &ISOShift, &BI2region, &discRevision);
	if (ret != 0) {
		ClearScreen();
		PrintInfo();
		PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*4,
			    "Could not launch the selected game (error %d).", ret);
		switch (ret) {
			case 1:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5,
					    "Unable to open the %s.",
					    CurDICMD == 0 ? "disc image file" : "disc drive");
				break;
			case 2:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5,
					    "Unable to read the disc image header.");
				break;
			case 3:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5, "Unable to read the CISO bi2.bin area.");
				break;
			case 4:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5, "Unable to open the extracted FST bi2.bin file.");
				break;
			case 5:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5, "Unable to read the extracted FST bi2.bin file.");
				break;
			default:
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*5, "Unknown error code.");
				break;
		}

		if (CurDICMD) {
			char unkdev[32];
			const char *device;
			switch (CurDICMD) {
				case DIP_CMD_NORMAL:
					device = "GameCube disc";
					break;
				case DIP_CMD_DVDR:
					device = "DVD-R";
					break;
				default:
					snprintf(unkdev, sizeof(unkdev), "Unknown (CMD: 0x%02X)", CurDICMD);
					device = unkdev;
					break;
			}
			PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*7, "Device: %s", device);
		} else {
			PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*7,
				    "File: %s:%.54s", GetRootDevice(), ncfg->GamePath);
			PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*8,
				    "Check that the storage device is still connected.");
		}

		PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*20, "Returning to loader in 10 seconds.");
		UpdateScreen();
		VIDEO_WaitVSync();

		// Wait 10 seconds...
		usleep(10000000);

		// Return to the loader.
		ExitToLoader(1);
	}

	{
		const char *warning = SusamuneDiscRevisionWarning(ncfg->GameID, discRevision);
		if (warning) ShowMessageScreenAndWaitForPower(warning);
	}

	// Save the ISO shift value for multi-game discs.
	*(vu32*)0xD300300C = ISOShift;

//Set Language
	if(ncfg->Language == NIN_LAN_AUTO || ncfg->Language >= NIN_LAN_LAST)
	{
		switch (CONF_GetLanguage())
		{
			case CONF_LANG_GERMAN:
				ncfg->Language = NIN_LAN_GERMAN;
				break;
			case CONF_LANG_FRENCH:
				ncfg->Language = NIN_LAN_FRENCH;
				break;
			case CONF_LANG_SPANISH:
				ncfg->Language = NIN_LAN_SPANISH;
				break;
			case CONF_LANG_ITALIAN:
				ncfg->Language = NIN_LAN_ITALIAN;
				break;
			case CONF_LANG_DUTCH:
				ncfg->Language = NIN_LAN_DUTCH;
				break;
			default:
				ncfg->Language = NIN_LAN_ENGLISH;
				break;
		}
	}

#ifndef ENABLE_MEMCARD_EMU
	// Memory card emulation is disabled at build time: clear the flag before it
	// is used or handed to the kernel, so neither the card file below nor any
	// emulation code path (all gated on NIN_CFG_MEMCARDEMU) runs. The game falls
	// back to real EXI/SRAM, i.e. no memory card present. Define
	// ENABLE_MEMCARD_EMU to restore the stock behaviour.
	ncfg->Config &= ~(NIN_CFG_MEMCARDEMU | NIN_CFG_MC_MULTI);
	ncfg->MemCardBlocks = 0;
#endif

	if(ncfg->Config & NIN_CFG_MEMCARDEMU)
	{
		// Memory card emulation is enabled.
		// Set up the memory card file.
		char BasePath[20];
		snprintf(BasePath, sizeof(BasePath), "%s:/apps/gc_devo", GetRootDevice());
		f_mkdir_char(BasePath);

		char MemCardName[10];
		memset(MemCardName, 0, 10);
		if ( ncfg->Config & NIN_CFG_MC_MULTI )
		{
			// "Multi" mode is enabled.
			// Use one memory card for USA/PAL games,
			// and another memory card for JPN games.
			switch (BI2region)
			{
				case BI2_REGION_JAPAN:
				case BI2_REGION_SOUTH_KOREA:
				default:
					// JPN games.
					memcpy(MemCardName, "memcard_j", 9);
					break;

				case BI2_REGION_USA:
				case BI2_REGION_PAL:
					// USA/PAL games.
					memcpy(MemCardName, "memcard", 7);
					break;
			}
		}
		else
		{
			// One card per game.
			memcpy(MemCardName, &(ncfg->GameID), 4);
		}

		char MemCard[32];
		snprintf(MemCard, sizeof(MemCard), "%s/%s.bin", BasePath, MemCardName);
		gprintf("Using %s as Memory Card.\r\n", MemCard);
		FIL f;
		if (f_open_char(&f, MemCard, FA_READ|FA_OPEN_EXISTING) != FR_OK)
		{
			// Memory card file not found. Create it.
			if(GenerateMemCard(MemCard, BI2region) == false)
			{
				ClearScreen();
				ShowMessageScreenAndExit("Failed to create Memory Card File!", 1);
			}
		}
		else
		{
			// Memory card file found.
			f_close(&f);
		}
	}
	else
	{
		// Using real memory card slots. (Wii only)
		// Setup real SRAM language.
		syssram *sram;
		sram = __SYS_LockSram();
		sram->lang = ncfg->Language;
		__SYS_UnlockSram(1); // 1 -> write changes
		while(!__SYS_SyncSram());
	}


	WPAD_Disconnect(0);
	WPAD_Disconnect(1);
	WPAD_Disconnect(2);
	WPAD_Disconnect(3);

	WUPC_Shutdown();
	WPAD_Shutdown();

	#define GCN_IPL_SIZE SUSAMUNE_LAUNCHER_GCN_IPL_SIZE
	#define TRI_IPL_SIZE NIN_MEM2_SEGABOOT_SIZE
	void *iplbuf = (void*)SUSAMUNE_LAUNCHER_GCN_IPL_PPC_BASE;
	bool useipl = false;
	bool useipltri = false;
	ncfg->Config &= ~NIN_CFG_GCN_IPL_STAGED;

	//Check if game is Triforce game
	u32 IsTRIGame = 0;
	// These IDs came from the validated disc header; Sunshine is not Triforce.
	if (ncfg->GameID != 0x47545050 &&
	    ncfg->GameID != 0x474D534A && ncfg->GameID != 0x474D5345 &&
	    ncfg->GameID != 0x474D5350)
		IsTRIGame = TRISetupGames(ncfg->GamePath, CurDICMD, ISOShift);

	if (!(ncfg->Config & (NIN_CFG_SKIP_IPL)))
	{
		if(IsTRIGame == 0)
		{
			// Attempt to load the GameCube IPL.
			char iplchar[32];
			iplchar[0] = 0;
			
			//screw the rules, one ipl to rule them all
			snprintf(iplchar, sizeof(iplchar), "%s:/apps/gc_devo/ipl.bin", GetRootDevice());
#if 0
			switch (BI2region)
			{
				case BI2_REGION_USA:
					snprintf(iplchar, sizeof(iplchar), "%s:/apps/gc_devo/ipl_u.bin", GetRootDevice());
					break;

				case BI2_REGION_JAPAN:
				case BI2_REGION_SOUTH_KOREA:
				default:
					snprintf(iplchar, sizeof(iplchar), "%s:/apps/gc_devo/ipl_j.bin", GetRootDevice());
					break;

				case BI2_REGION_PAL:
					// FIXME: PAL IPL is broken on Wii U.
					if (!IsWiiU())
						snprintf(iplchar, sizeof(iplchar), "%s:/apps/gc_devo/ipl_p.bin", GetRootDevice());
					break;
			}
#endif

			FIL f;
			if (iplchar[0] != 0 &&
			    f_open_char(&f, iplchar, FA_READ|FA_OPEN_EXISTING) == FR_OK)
			{
				if (f.obj.objsize == GCN_IPL_SIZE)
				{
					UINT read;
					DCInvalidateRange(iplbuf, GCN_IPL_SIZE);
					FRESULT result = f_read(&f, iplbuf, GCN_IPL_SIZE,
						&read);
					DCFlushRange(iplbuf, GCN_IPL_SIZE);
					useipl = (result == FR_OK && read == GCN_IPL_SIZE);
					if (useipl)
						ncfg->Config |= NIN_CFG_GCN_IPL_STAGED;
				}
				f_close(&f);
			}
		}
		else
		{
			// Attempt to load the Triforce IPL. (segaboot)
			char iplchar[32];
			snprintf(iplchar, sizeof(iplchar), "%s:/apps/gc_devo/segaboot.bin", GetRootDevice());
			FIL f;
			if (f_open_char(&f, iplchar, FA_READ|FA_OPEN_EXISTING) == FR_OK)
			{
				if (f.obj.objsize == TRI_IPL_SIZE)
				{
					f_lseek(&f, 0x20);
					void *iplbuf = (void*)NIN_MEM2_SEGABOOT_PPC_BASE;
					UINT read;
					f_read(&f, iplbuf, TRI_IPL_SIZE - 0x20, &read);
					useipltri = (read == (TRI_IPL_SIZE - 0x20));
					
					//check for 480p
					if(progressive) {
						*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x824AA - 0x20) = 2; //NTSC 480p
						*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x824BE - 0x20) = 0; //no field rendering
						
						//other video mode, unused?
						//*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x8A202 - 0x20) = 2; //NTSC 480p
						//*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x8A216 - 0x20) = 0; //no field rendering
					}
					//no deflicker
					//if(sharp) {
						//It normally has no deflicker, but you can change it here 
					//	*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x824DA - 0x20) = 0;
					//	*(u32 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x824DC - 0x20) = 0x15001500;
					//	*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x824E0 - 0x20) = 0;
						
						//other mode, has df
					//	*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x8A232 - 0x20) = 0;
					//	*(u32 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x8A234 - 0x20) = 0x15161500;
					//	*(s16 *)(NIN_MEM2_SEGABOOT_PPC_BASE + 0x8A238 - 0x20) = 0;
					//}
				}
				f_close(&f);
			}
		}
	}

	//Check for Sonic Mega Collection (NTSC-U)
	//and load ROM.BIN from disk to MEM2 to replace Ristar
//	SMC_ROM();
	
	//always 0 unless changed by filepatches
	ncfg->SkipProgAsk = 0;
	
	//only write playlog if patch.txt says so
	ncfg->SkipPlaylog = 1;
	
	//just needs to be higher than 4999
	ncfg->CardDelay = 0xFFFF;
	
	//read patches from GAMEID.txt to mem2, which in patch.c will be applied to mem1
	srand (time (0));
	const char *filePatchError = SetFilePatches();
	if (filePatchError)
	{
		ShowMessageScreen(filePatchError);
		usleep(5000000);
		ExitToLoader(1);
	}

	// Last disc/FAT read into the loader-only buffer. The payload is flushed
	// before its ready header and survives the handoff as the ghost record slot.
	SusamuneStageShadowAsset(GetRootDevice(), ncfg->GamePath, CurDICMD,
		ISOShift, wiiVCInternal);

	//stage mod_<region>.bin for this disc; the kernel copies it into MEM1
	SusamuneLoadMod(ncfg->GameID);
	
	// More SMC stuff
//	u8 sonic = 0;
//	for(sonic = 0; sonic < 14; ++sonic)
//		SMC_ScanROM(sonic);

	// dump mem2 area
/*	FIL CodeFD;
	if( f_open_char( &CodeFD, "sd:/codes/mem2.bin", FA_WRITE|FA_CREATE_ALWAYS ) == FR_OK )
	{
		void *patchbuf = (void*)NIN_MEM2_FILE_PATCH_PPC_BASE;
		
		UINT wrote;
		f_write(&CodeFD, patchbuf, 32*1024, &wrote);
		f_close(&CodeFD);
	}*/

	MoonshineGhostMemoryPublish(ncfg->GameID);
	MoonshineMem2AuditCapture(2);
	MoonshineMem2AuditWrite(GetRootDevice());
	//sync changes
	CloseDevices();

	if(wiiVCInternal)
	{
		WDVD_FST_Unmount();
		WDVD_Close();
	}

	//before flushing do game specific patches
	if(ncfg->Config & NIN_CFG_FORCE_PROG &&
			ncfg->GameID == 0x47584745)
	{	//Mega Man X Collection does progressive in-game so
		//forcing it would mess with the internal game setup
		gprintf("Disabling Force Progressive for this game\r\n");
		ncfg->Config &= ~NIN_CFG_FORCE_PROG;
	}

	//make sure the cfg gets to the kernel
	DCStoreRange((void*)ncfg, sizeof(NIN_CFG));

	//setup playlog if the file exists, boot time needs to be updated
	Playlog_Set();

//set current time
	u32 bias = 0, cur_time = 0;
	__SYS_GetRTC(&cur_time);
	if(CONF_GetCounterBias(&bias) >= 0)
		cur_time += bias;
	settime(secs_to_ticks(cur_time));
//hand over approx time passed since 1970
	*(vu32*)0xD3003424 = (cur_time+946684800);

//set status for kernel to start running
	*(vu32*)0xD3003420 = 0x0DEA;
	while(1)
	{
		DCInvalidateRange( STATUS, 0x20 );
		if( STATUS_LOADING == 0xdeadbeef )
			break;

		{
			// Replace the retained EFB only when a new status frame is ready.
			ClearScreen();
			PrintInfo();

			PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*6, "Loading patched kernel... %d", STATUS_LOADING);
			if(STATUS_LOADING == 0)
			{
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*7, "ES_Init...");
				// Cleans the -1 when it's past it to avoid confusion if another error happens. e.g. before it showed "81" instead of "8" if the controller was unplugged.
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X + 163, MENU_POS_Y + 20*6, " ");
			}
			if((STATUS_LOADING > 0 || abs(STATUS_LOADING) > 1) && STATUS_LOADING < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*7, "ES_Init... Done!");
			if(STATUS_LOADING == 2)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*8, "Initing storage devices...");
			if(abs(STATUS_LOADING) > 2 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*8, "Initing storage devices... Done!");
			if(STATUS_LOADING == -2)
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*8, "Initing storage devices... Error! %d  Shutting down", STATUS_ERROR);
			if(STATUS_LOADING == 3)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*9, "Mounting USB/SD device...");
			if(abs(STATUS_LOADING) > 3 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*9, "Mounting USB/SD device... Done!");
			if(STATUS_LOADING == -3)
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*9, "Mounting USB/SD device... Error! %d  Shutting down", STATUS_ERROR);
			if(STATUS_LOADING == 5) {
	/* 			if (timeout == 0)
					timeout = ticks_to_secs(gettime()) + 20; // Set timer for 20 seconds
				else if (timeout <= ticks_to_secs(gettime())) {
					STATUS_ERROR = -7;
					DCFlushRange(STATUS, 0x20);
					usleep(100);
					//memset( (void*)0x92f00000, 0, 0x100000 );
					//DCFlushRange( (void*)0x92f00000, 0x100000 );
					//ExitToLoader(1);
				}*/
				PrintFormat(DEFAULT_SIZE, (STATUS_ERROR == -7) ? MAROON:BLACK, MENU_POS_X, MENU_POS_Y + 20*10, (STATUS_ERROR == -7) ? "Checking FS... Timeout!" : "Checking FS...");
			}
			if(abs(STATUS_LOADING) > 5 && abs(STATUS_LOADING) < 20)
			{
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*10, "Checking FS... Done!");
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*11, "Drive size: %.02f%s Sector size: %d", STATUS_DRIVE, STATUS_GB_MB ? "GB" : "MB", STATUS_SECTOR);
			}
			if(STATUS_LOADING == -5)
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*10, "Checking FS... Error! %d Shutting down", STATUS_ERROR);
			if(STATUS_LOADING == 6)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*12, "ES_LoadModules...");
			if(abs(STATUS_LOADING) > 6 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*12, "ES_LoadModules... Done!");
			if(STATUS_LOADING == -6)
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*12, "ES_LoadModules... Error! %d Shutting down", STATUS_ERROR);
			if(STATUS_LOADING == 7)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*13, "Loading config...");
			if(abs(STATUS_LOADING) > 7 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*13, "Loading config... Done!");
			/*if(STATUS_LOADING == 8)
			{
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... ");
				if ( STATUS_ERROR == 1)
				{
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*15, "          Make sure the Controller is plugged in");
				}
				else
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*15, "%50s", " ");
			}
			if(abs(STATUS_LOADING) > 8 && abs(STATUS_LOADING) < 20)
			{
				if (ncfg->Config & NIN_CFG_NATIVE_SI)
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using ONLY NATIVE Gamecube Ports");
				else if ((ncfg->MaxPads == 1) && (ncfg->Config & NIN_CFG_HID))
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using Gamecube and HID Ports");
				else if ((ncfg->MaxPads > 0) && (ncfg->Config & NIN_CFG_HID))
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using Gamecube, HID, and BT Ports");
				else if (ncfg->MaxPads > 0)
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using Gamecube and BT Ports");
				else if (ncfg->Config & NIN_CFG_HID)
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using HID and Bluetooth Ports");
				else
					PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Using Bluetooth Ports... Done!");
			}
			if(STATUS_LOADING == -8)
			{
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*14, "Init HID devices... Failed! Shutting down");
				switch (STATUS_ERROR)
				{
					case -1:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "No Controller plugged in! %25s", " ");
						break;
					case -2:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Missing %s:/controller.ini %20s", GetRootDevice(), " ");
						break;
					case -3:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Controller does not match %s:/controller.ini %6s", GetRootDevice(), " ");
						break;
					case -4:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Invalid Polltype in %s:/controller.ini %12s", GetRootDevice(), " ");
						break;
					case -5:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Invalid DPAD value in %s:/controller.ini %9s", GetRootDevice(), " ");
						break;
					case -6:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "PS3 controller init error %25s", " ");
						break;
					case -7:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Gamecube adapter for Wii u init error %13s", " ");
						break;
					default:
						PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15, "Unknown error %d %35s", STATUS_ERROR, " ");
						break;
				}
			}*/
			if(STATUS_LOADING == 9)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init DI... %40s", " ");
			if(abs(STATUS_LOADING) > 9 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*14, "Init DI... Done! %35s", " ");
			if(STATUS_LOADING == 10)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*15, "Init CARD...");
			if(STATUS_LOADING == -10 && STATUS_ERROR == (u32)-5)
				PrintFormat(DEFAULT_SIZE, MAROON, MENU_POS_X, MENU_POS_Y + 20*15,
					"Memory cards exceed 3 MiB. Files were not changed.");
			if(abs(STATUS_LOADING) > 10 && abs(STATUS_LOADING) < 20)
				PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*15, "Init CARD... Done!");
			GRRLIB_RenderPreserve();
		}
		while((STATUS_LOADING < -1) && (STATUS_LOADING > -20)) //displaying a fatal error
				; //do nothing wait for shutdown
	}
	PrintFormat(DEFAULT_SIZE, BLACK, MENU_POS_X, MENU_POS_Y + 20*17, "Nintendont kernel looping, loading game...");
	GRRLIB_Render();
//	memcpy( (void*)0x80000000, (void*)0x90140000, 0x1200000 );
	SusamuneMusicShutdown();
	SusamuneThemeShutdown(&background);
	GRRLIB_FreeTexture(background);
	FreeLauncherFont();
	GRRLIB_Exit();

	gprintf("GameRegion:");

	u32 vidForce = (ncfg->VideoMode & NIN_VID_FORCE);
	u32 vidForceMode = (ncfg->VideoMode & NIN_VID_FORCE_MASK);

	progressive = (ncfg->Config & NIN_CFG_FORCE_PROG) ;
	//	&& !useipltri; //SUSO: removed !useipl

	switch (BI2region)
	{
		case BI2_REGION_PAL:
			if (progressive || (vidForce &&
			    (vidForceMode == NIN_VID_FORCE_PAL60 ||
			     vidForceMode == NIN_VID_FORCE_MPAL ||
			     vidForceMode == NIN_VID_FORCE_NTSC)))
			{
				// PAL60 and/or PAL-M
				*(vu32*)0x800000CC = 5;
			}
			else
			{
				// PAL50
				*(vu32*)0x800000CC = 1;
			}
			vmode = &TVPal528IntDf;
			break;

		case BI2_REGION_USA:
			if ((vidForce && vidForceMode == NIN_VID_FORCE_MPAL) ||
			    (!vidForce && CONF_GetVideo() == CONF_VIDEO_MPAL))
			{
				// PAL-M
				*(vu32*)0x800000CC = 3;
				vmode = &TVMpal480IntDf;
			}
			else
			{
				// NTSC
				*(vu32*)0x800000CC = 0;
				vmode = &TVNtsc480IntDf;
			}
			break;

		case BI2_REGION_JAPAN:
		case BI2_REGION_SOUTH_KOREA:
		default:
			// NTSC
			*(vu32*)0x800000CC = 0;
			vmode = &TVNtsc480IntDf;
			break;
	}

	if(progressive)
		vmode = &TVNtsc480Prog;
	else if(vidForce)
	{
		switch(vidForceMode)
		{
			case NIN_VID_FORCE_PAL50:
				vmode = &TVPal528IntDf;
				break;
			case NIN_VID_FORCE_PAL60:
				vmode = &TVEurgb60Hz480IntDf;
				break;
			case NIN_VID_FORCE_MPAL:
				vmode = &TVMpal480IntDf;
				break;
			case NIN_VID_FORCE_NTSC:
			default:
				vmode = &TVNtsc480IntDf;
				break;
		}
	}
	if((ncfg->Config & NIN_CFG_MEMCARDEMU) == 0) //setup real sram video
	{
		syssram *sram;
		sram = __SYS_LockSram();
		sram->display_offsetH = ncfg->SramOffset;	// Clear Offset
		sram->flags		&= ~0x80;	// Clear Progmode
		sram->flags		&= ~3;		// Clear Videomode

		// PAL60 flag.
		if (BI2region == BI2_REGION_PAL)
		{
			// Enable PAL60.
			sram->ntd |= 0x40;

			if (progressive)
				sram->flags |= 0x80;
		}
		else
		{
			// Disable PAL60.
			sram->ntd &= 0x40;

			// NTSC Prince of Persia Warrior Within set to Spanish
			// actually has a bug that cant display the progressive
			// screen question so dont set progressive flag in that
			bool spPopWW = (ncfg->GameID == 0x47324F45 &&
							ncfg->Language == NIN_LAN_SPANISH);

			// Set the progressive scan flag if a component cable
			// is connected (or HDMI on Wii U), unless we're loading
			// BMX XXX, since that game won't even boot on a real
			// GameCube if a component cable is connected.
			if ((ncfg->GameID >> 8) != 0x474233 && !spPopWW &&
				(ncfg->VideoMode & NIN_VID_PROG) && !ncfg->SkipProgAsk)
			{
				sram->flags |= 0x80;
			}
		}

		if(*(vu32*)0x800000CC == 1 || *(vu32*)0x800000CC == 5)
			sram->flags	|= 1; //PAL Video Mode
		__SYS_UnlockSram(1); // 1 -> write changes
		while(!__SYS_SyncSram());
	}
	
	ReconfigVideo(vmode);
	VIDEO_SetBlack(FALSE);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if(vmode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
	else while(VIDEO_GetNextField())
		VIDEO_WaitVSync();

	*(u16*)(0xCC00501A) = 156;	// DSP refresh rate
	/* from libogc, get all gc pads to work */
	u32 buf[2];
	u32 bits = 0;
	u8 chan;
	for(chan = 0; chan < 4; ++chan)
	{
		bits |= (0x80000000>>chan);
		SI_GetResponse(chan,(void*)buf);
		SI_SetCommand(chan,(0x00000300|0x00400000));
		SI_EnablePolling(bits);
	}
	*(vu32*)0xD3003004 = 1; //ready up HID Thread

	VIDEO_SetBlack(TRUE);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if(vmode->viTVMode & VI_NON_INTERLACE)
		VIDEO_WaitVSync();
	else while(VIDEO_GetNextField())
		VIDEO_WaitVSync();
	GX_AbortFrame();

	DCFlushRange((void*)0x93000000, 0x3000);

	DCInvalidateRange((void*)0x93010010, 0x10000);
	memcpy((void*)0x93010010, loader_stub, 0x1800);
	memcpy((void*)0x93011810, stub_bin, stub_bin_size);
	DCFlushRange((void*)0x93010010, 0x10000);

	DCInvalidateRange((void*)0x93020000, 0x10000);
	memset((void*)0x93020000, 0, 0x10000);
	DCFlushRange((void*)0x93020000, 0x10000);

	DCInvalidateRange((void*)0x93003000, 0x200);
	//*(vu32*)0x93003000 = currev; //set kernel rev (now in LoadKernel)
	*(vu32*)0x93003008 = 0x80000004; //just some address for SIGetType
	//0x9300300C is already used for multi-iso
	memset((void*)0x93003010, 0, 0x190); //clears alot of pad stuff
	strcpy((char*)0x930031A0, "ARStartDMA: %08x %08x %08x\n"); //ARStartDMA Debug
	memset((void*)0x930031E0, 0, 0x20); //clears tgc stuff
	DCFlushRange((void*)0x93003000, 0x200);

	//lets prevent weird events
	__STM_Close();

	//THIS thing right here, it interrupts some games and breaks them
	//To fix that, call ExecSuspendScheduler so WC24 just sleeps
	u32 out = 0;
	fd = IOS_Open("/dev/net/kd/request", 0);
	IOS_Ioctl(fd, IOCTL_ExecSuspendScheduler, NULL, 0, &out, 4);
	IOS_Close(fd);

	write16(0xD8B420A, 0); //disable MEMPROT again after reload
	//u32 level = IRQ_Disable();
	__exception_closeall();
	__lwp_thread_closeall();

	MoonshineCacheMemoryPublish(ncfg->GameID);
	DVDStartCache(); //waits for kernel start
	DCInvalidateRange((void*)0x90000000, 0x1000000);
	memset((void*)(void*)0x90000000, 0, 0x1000000); //clear ARAM
	DCFlushRange((void*)0x90000000, 0x1000000);

	gprintf("Game Start\n");
	//alow interrupts on Y2
	write32(0x0d000004,0x22);
	if(useipl)
	{
		//Determine if bios should be sharp
		bool sharp = false;
		u32 VideoModeVal = ncfg->VideoMode & NIN_VID_MASK;
		if(VideoModeVal == NIN_VID_FORCE)
			sharp = true;
		
		// this is unfinished, I can't test anything beyond my setup
		int tvtype = CONF_GetVideo();
		if(progressive) {
			if(tvtype == CONF_VIDEO_PAL)
				tvtype = 0x16;
			else
				tvtype = 0x02;
		} else {
			if(tvtype == CONF_VIDEO_PAL)
				tvtype = 0x14;
			else if(tvtype == CONF_VIDEO_MPAL)
				tvtype = 0x08;
			else
				tvtype = 0x00;
		}
		
		load_ipl(iplbuf, progressive, sharp, jingle, tvtype);
		DCInvalidateRange(iplbuf, GCN_IPL_SIZE);
		*(vu32*)0xD3003420 = 0x5DEA;
		while(*(vu32*)0xD3003420 == 0x5DEA) ;
		/* Patches */
		DCInvalidateRange((void*)0x80001000, 0x2000);
		ICInvalidateRange((void*)0x80001000, 0x2000);
		/* IPL */
		DCInvalidateRange((void*)0x81300000, 0x300000);
		ICInvalidateRange((void*)0x81300000, 0x300000);
		/* Seems to boot more stable this way */
		//gprintf("Using 32kHz DSP (No Resample)\n");
		write32(0xCD806C00, 0x68);
	}
	else //use our own loader
	{
		if(useipltri)
		{
			*(vu32*)0xD3003420 = 0x6DEA;
			while(*(vu32*)0xD3003420 == 0x6DEA) ;
		}
		memcpy((void*)0x81300000, multidol_ldr_bin, multidol_ldr_bin_size);
		DCFlushRange((void*)0x81300000, multidol_ldr_bin_size);
		ICInvalidateRange((void*)0x81300000, multidol_ldr_bin_size);
	}
	asm volatile (
		"lis %r3, 0x8130\n"
		"mtlr %r3\n"
		"blr\n"
	);
	//IRQ_Restore(level);

	return 0;
}
