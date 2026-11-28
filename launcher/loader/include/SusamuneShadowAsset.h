#ifndef SUSAMUNE_SHADOW_ASSET_H
#define SUSAMUNE_SHADOW_ASSET_H

#include <gccore.h>
#include <stdbool.h>

void SusamuneStageShadowAsset(const char *gameDevice, const char *gamePath,
	u32 discCommand, u32 isoShift, bool wiiVcInternal);

void SusamunePublishPackedShadow(u32 fileLimit);

#endif
