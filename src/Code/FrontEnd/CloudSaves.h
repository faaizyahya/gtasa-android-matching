// Partial: declarations are added as decompiled units need them.
#pragma once

#include "../../SC/Android/socialclub/common/socialclub/scbackend/ScCloud.h"

extern bool TempSignIn;
extern int NextCheckTime;
bool IsSCCloudAvailable();
bool IsSCCloudFree();
void SaveSCCloudGameToDisk(int SlotNum, void *pSaveData, int nBytes);
extern int CloudSaveState;
void UpdateCloudSaves();
extern cloudMod myCloudSaves[2];
extern const char *cloudFilename[2];
void WriteCloudInfo();
extern bool isWatching;
void AddSCCloudWatch();
bool NewSCCloudSaveAvailable(int SlotNum);
void SaveGameToSCCloud(int SlotNum, const char *saveGameData, int filesize);
void OS_ApplicationPreinit();
void SCCloudSaveStateUpdate();

// C, defined outside the game code (no DWARF); its declaration's home is unconfirmed
#if !defined(INDOROLEPLAY_STANDALONE)
extern "C" const char *GetRockstarID();
#endif
