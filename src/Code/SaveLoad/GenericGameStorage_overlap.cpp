#include "../Renderer/specialfx.h"
#include "GenericGameStorage.h"
#include "pcsave.h"
#include "../Audio/AERadioTrackManager.h"
#include "../Buildings/IplStore.h"
#include "../Control/cheat.h"
#include "../Control/entryexits.h"
#include "../Control/gamelogic.h"
#include "../Control/gangwars.h"
#include "../Control/garages.h"
#include "../Control/pathfind.h"
#include "../Control/pickups.h"
#include "../Control/restart.h"
#include "../Control/script.h"
#include "../Control/setpieces.h"
#include "../Control/shopping.h"
#include "../Control/stuntjump.h"
#include "../Control/tag.h"
#include "../Core/General.h"
#include "../Core/KeyGen.h"
#include "../Core/Pad.h"
#include "../Core/Pools.h"
#include "../Core/Stats.h"
#include "../Core/World.h"
#include "../Core/fileMgr.h"
#include "../Core/player.h"
#include "../Core/zones.h"
#include "../FrontEnd/Frontend.h"
#include "../FrontEnd/MobileMenu.h"
#include "../FrontEnd/CloudSaves.h"
#include "../FrontEnd/Radar.h"
#include "../FrontEnd/loadingscreen.h"
#include "../Peds/Gangs.h"
#include "../Peds/PedType.h"
#include "../Renderer/PostEffects.h"
#include "../Renderer/Streaming.h"
#include "../Vehicles/cargen.h"
#include <stdio.h>
#include <string.h>

int TotalLoadSize;
bool DoingCheckpointLoad;

static void MakeSaveNameSave(char *pName);

bool CGenericGameStorage::GenericSave(int SlotNum)
{
    CSimpleVariablesSaveStructure simpleVars;

    ResetFenceCount();

    ms_bFailed = false;

    if (!OpenFileForWriting())
        return false;

    ms_CheckSum = 0;

    for (int32 block = 0; block < BLOCK_NUMBLOCKS; block++)
    {
        bool lastUseDataFence = UseDataFence;
        UseDataFence = false;
        if (!SaveDataToWorkBuffer(ms_BlockTagName, 5))
        {
            CloseFile();
            return false;
        }
        UseDataFence = lastUseDataFence;

        switch (block)
        {
        case BLOCK_SIMPLE_VARIABLES:
            simpleVars.Construct();
            lastUseDataFence = UseDataFence;
            UseDataFence = false;
            ms_bFailed = !SaveDataToWorkBuffer(&simpleVars, sizeof(simpleVars));
            UseDataFence = lastUseDataFence;
            break;
        case BLOCK_SCRIPTS:
            CTheScripts::Save();
            break;
        case BLOCK_POOLS:
            CPools::Save();
            break;
        case BLOCK_GARAGES:
            CGarages::Save();
            break;
        case BLOCK_GAMELOGIC:
            CGameLogic::Save();
            break;
        case BLOCK_PATHS:
            ThePaths.Save();
            break;
        case BLOCK_PICKUPS:
            CPickups::Save();
            break;
        case BLOCK_PHONEINFO:
            break;
        case BLOCK_RESTART:
            CRestart::Save();
            break;
        case BLOCK_RADAR:
            CRadar::Save();
            break;
        case BLOCK_ZONES:
            CTheZones::Save();
            break;
        case BLOCK_GANGS:
            CGangs::Save();
            break;
        case BLOCK_CARGENERATORS:
            CTheCarGenerators::Save();
            break;
        case BLOCK_PEDGENERATORS:
            break;
        case BLOCK_AUDIOSCRIPTOBJECT:
            break;
        case BLOCK_PLAYERINFO:
            CWorld::Players[CWorld::PlayerInFocus].Save();
            break;
        case BLOCK_STATS:
            CStats::Save();
            break;
        case BLOCK_SETPIECES:
            CSetPieces::Save();
            break;
        case BLOCK_STREAMING:
            CStreaming::Save();
            break;
        case BLOCK_PEDTYPE:
            CPedType::Save();
            break;
        case BLOCK_TAGS:
            CTagManager::Save();
            break;
        case BLOCK_IPLS:
            CIplStore::Save();
            break;
        case BLOCK_SHOPPING:
            CShopping::Save();
            break;
        case BLOCK_GANGWARS:
            CGangWars::Save();
            break;
        case BLOCK_STUNTJUMPS:
            CStuntJumpManager::Save();
            break;
        case BLOCK_ENTRYEXIT:
            CEntryExitManager::Save();
            break;
        case BLOCK_RADIO:
            CAERadioTrackManager::Save();
            break;
        case BLOCK_USER_3DMARKERS:
            C3dMarkers::SaveUser3dMarkers();
            break;
        case BLOCK_POSTEFFECTS:
            CPostEffects::Save();
            break;
        }

        if (ms_bFailed)
        {
            CloseFile();
            return false;
        }
    }

    SaveBriefs();

    // a save is padded to whole work buffers, with the checksum (4 bytes) at the end of the last one
    uint32 amountToSave = ms_WorkBufferPos;
    int diff = SAVE_WORK_BUFFER_SIZE - 4 - amountToSave;
    if (diff < 0)
    {
        ms_WorkBufferPos = SAVE_WORK_BUFFER_SIZE;
        if (!SaveWorkBuffer(false))
        {
            CloseFile();
            return false;
        }
    }
    else
    {
        ms_WorkBufferPos += diff;
    }

    if (!SaveWorkBuffer(true))
    {
        CloseFile();
        return false;
    }

    bool bCloseSuccess = CloseFile();

    strncpy(ms_SaveFileNameJustSaved, ms_ValidSaveName, 259);

    if (!bCloseSuccess)
        return false;

    CPad::FixPadsAfterSave();
    return true;
}

bool IsGameResuming(bool reset)
{
    bool ret = DoingCheckpointLoad;
    if (reset == true)
        DoingCheckpointLoad = false;
    return ret;
}

bool CGenericGameStorage::GenericLoad(bool &bWrongVersion)
{
    TotalLoadSize = 0;

    ResetFenceCount();

    CSimpleVariablesSaveStructure simpleVarsCurrent, simpleVarsToLoad;
    uint32 versionNum;

    bool lastDataFence = UseDataFence;

    bWrongVersion = false;
    ms_bFailed = false;

    ms_CheckSum = 0;

    CCheat::ResetCheats();

    if (!OpenFileForReading(NULL, 0))
        return false;

    ms_bLoading = true;

    char tag[5];

    for (int32 block = 0; block < BLOCK_NUMBLOCKS; block++)
    {
        // saves before version 3 end before the post effects block
        if (block == BLOCK_POSTEFFECTS && m_currentSlotVersionNumber < 3)
            break;

        CLoadingScreen::NewChunkLoaded();

        bool lastUseDataFence = UseDataFence;
        UseDataFence = false;
        if (!LoadDataFromWorkBuffer(tag, 5))
        {
            CloseFile();
            return false;
        }
        UseDataFence = lastUseDataFence;

        if (CGeneral::faststrncmp(tag, ms_BlockTagName, 5) != 0)
        {
            if (block > 0)
            {
                ReportError((eBlocks)(block - 1), SLERROR_SYNC);
                // the simple variables are already applied: put the running game's back
                if (block - 1 == BLOCK_SIMPLE_VARIABLES)
                    simpleVarsCurrent.Extract(versionNum);
            }
            CloseFile();
            ms_bLoading = false;
            return false;
        }

        switch (block)
        {
        case BLOCK_SIMPLE_VARIABLES:
            simpleVarsCurrent.Construct();
            lastUseDataFence = UseDataFence;
            UseDataFence = false;
            ms_bFailed = !LoadDataFromWorkBuffer(&simpleVarsToLoad, sizeof(simpleVarsToLoad));
            UseDataFence = lastUseDataFence;
            if (!ms_bFailed)
            {
                simpleVarsToLoad.Extract(versionNum);
                m_currentSlotVersionNumber = GetSavedVersionNumber(versionNum);
                // versions 0 and 1 (or a key that matches none) can't be loaded; version 2 saves have data fences
                if (m_currentSlotVersionNumber <= 1)
                {
                    simpleVarsCurrent.Extract(versionNum);
                    CloseFile();
                    bWrongVersion = true;
                    return false;
                }
                if (m_currentSlotVersionNumber == 2)
                    UseDataFence = true;
            }
            break;
        case BLOCK_SCRIPTS:
            CTheScripts::Load();
            break;
        case BLOCK_POOLS:
            if (CPools::Load() == true)
                CTheScripts::DoScriptSetupAfterPoolsHaveLoaded();
            break;
        case BLOCK_GARAGES:
            CGarages::Load();
            break;
        case BLOCK_GAMELOGIC:
            CGameLogic::Load();
            break;
        case BLOCK_PATHS:
            ThePaths.Load();
            break;
        case BLOCK_PICKUPS:
            CPickups::Load();
            break;
        case BLOCK_PHONEINFO:
            break;
        case BLOCK_RESTART:
            CRestart::Load();
            break;
        case BLOCK_RADAR:
            CRadar::Load();
            break;
        case BLOCK_ZONES:
            CTheZones::Load();
            break;
        case BLOCK_GANGS:
            CGangs::Load();
            break;
        case BLOCK_CARGENERATORS:
            CTheCarGenerators::Load();
            break;
        case BLOCK_PEDGENERATORS:
            break;
        case BLOCK_AUDIOSCRIPTOBJECT:
            break;
        case BLOCK_PLAYERINFO:
            CWorld::Players[CWorld::PlayerInFocus].Load();
            break;
        case BLOCK_STATS:
            CStats::Load();
            break;
        case BLOCK_SETPIECES:
            CSetPieces::Load();
            break;
        case BLOCK_STREAMING:
            CStreaming::Load();
            break;
        case BLOCK_PEDTYPE:
            CPedType::Load();
            break;
        case BLOCK_TAGS:
            CTagManager::Load();
            break;
        case BLOCK_IPLS:
            CIplStore::Load();
            break;
        case BLOCK_SHOPPING:
            CShopping::Load();
            break;
        case BLOCK_GANGWARS:
            CGangWars::Load();
            break;
        case BLOCK_STUNTJUMPS:
            CStuntJumpManager::Load();
            break;
        case BLOCK_ENTRYEXIT:
            CEntryExitManager::Load();
            break;
        case BLOCK_RADIO:
            CAERadioTrackManager::Load();
            break;
        case BLOCK_USER_3DMARKERS:
            C3dMarkers::LoadUser3dMarkers();
            break;
        case BLOCK_POSTEFFECTS:
            CPostEffects::Load();
            break;
        }

        if (ms_bFailed)
        {
            ReportError((eBlocks)block, SLERROR_LOAD);
            CloseFile();
            ms_bLoading = false;
            UseDataFence = lastDataFence;
            return false;
        }
    }

    LoadBriefs();

    ms_bLoading = false;
    UseDataFence = lastDataFence;

    if (!CloseFile())
        return false;

    DoGameSpecificStuffAfterSucessLoad();

    DoAnytimeSavingStuffAfterSucessLoad();
    CLoadingScreen::Shutdown(false);

    return true;
}

void CGenericGameStorage::ReportError(eBlocks block, eSaveLoadError error)
{
    char blockName[40];
    char message[100];

    switch (block)
    {
    case BLOCK_SIMPLE_VARIABLES:
        strcpy(blockName, "SIMPLE_VARIABLES");
        break;
    case BLOCK_SCRIPTS:
        strcpy(blockName, "SCRIPTS");
        break;
    case BLOCK_POOLS:
        strcpy(blockName, "POOLS");
        break;
    case BLOCK_GARAGES:
        strcpy(blockName, "GARAGES");
        break;
    case BLOCK_GAMELOGIC:
        strcpy(blockName, "GAMELOGIC");
        break;
    case BLOCK_PATHS:
        strcpy(blockName, "PATHS");
        break;
    case BLOCK_PICKUPS:
        strcpy(blockName, "PICKUPS");
        break;
    case BLOCK_PHONEINFO:
        strcpy(blockName, "PHONEINFO");
        break;
    case BLOCK_RESTART:
        strcpy(blockName, "RESTART");
        break;
    case BLOCK_RADAR:
        strcpy(blockName, "RADAR");
        break;
    case BLOCK_ZONES:
        strcpy(blockName, "ZONES");
        break;
    case BLOCK_GANGS:
        strcpy(blockName, "GANGS");
        break;
    case BLOCK_CARGENERATORS:
        strcpy(blockName, "CAR GENERATORS");
        break;
    case BLOCK_PEDGENERATORS:
        strcpy(blockName, "PED GENERATORS");
        break;
    case BLOCK_AUDIOSCRIPTOBJECT:
        strcpy(blockName, "AUDIO SCRIPT OBJECT");
        break;
    case BLOCK_PLAYERINFO:
        strcpy(blockName, "PLAYERINFO");
        break;
    case BLOCK_STATS:
        strcpy(blockName, "STATS");
        break;
    case BLOCK_SETPIECES:
        strcpy(blockName, "SET PIECES");
        break;
    case BLOCK_STREAMING:
        strcpy(blockName, "STREAMING");
        break;
    case BLOCK_PEDTYPE:
        strcpy(blockName, "PED TYPES");
        break;
    case BLOCK_TAGS:
        strcpy(blockName, "TAGS");
        break;
    case BLOCK_IPLS:
        strcpy(blockName, "IPLS");
        break;
    case BLOCK_SHOPPING:
        strcpy(blockName, "SHOPPING");
        break;
    case BLOCK_GANGWARS:
        strcpy(blockName, "GANGWARS");
        break;
    case BLOCK_STUNTJUMPS:
        strcpy(blockName, "STUNTJUMPS");
        break;
    case BLOCK_USER_3DMARKERS:
        strcpy(blockName, "USER3DMARKERS");
        break;
    case BLOCK_POSTEFFECTS:
        strcpy(blockName, "POSTEFFECTS");
        break;
    }

    // the message is built but never shown; BLOCK_ENTRYEXIT and BLOCK_RADIO have no case, so blockName stays
    // uninitialised for them
    // the original's: saving errors say "Loading sync error" and sync errors "Saving error"
    switch (error)
    {
    case SLERROR_SAVE:
        sprintf(message, "Loading sync error: %s", blockName);
        break;
    case SLERROR_LOAD:
        sprintf(message, "Loading error: %s", blockName);
        break;
    case SLERROR_SYNC:
        sprintf(message, "Saving error: %s", blockName);
        break;
    }
}

bool CGenericGameStorage::_SaveDataToWorkBuffer(void *pData, int32 SizeOfData)
{
    if (ms_bFailed)
        return false;

    if (UseDataFence)
        AddDataFence();

    if (SizeOfData < 1)
        return true;

    if (ms_WorkBufferPos + SizeOfData > SAVE_WORK_BUFFER_SIZE)
    {
        int32 bufferSpaceLeft = SAVE_WORK_BUFFER_SIZE - ms_WorkBufferPos;

        bool lastUseDataFence = UseDataFence;
        UseDataFence = false;
        if (_SaveDataToWorkBuffer(pData, bufferSpaceLeft) != true)
            return false;
        UseDataFence = lastUseDataFence;

        SizeOfData -= bufferSpaceLeft;
        pData = (uint8 *)pData + bufferSpaceLeft;

        if (SaveWorkBuffer(false) != true)
            return false;
    }

    memcpy(&_ms_WorkBuffer[ms_WorkBufferPos], pData, SizeOfData);
    ms_WorkBufferPos += SizeOfData;

    return true;
}

bool CGenericGameStorage::SaveWorkBuffer(bool bWithChecksum)
{
    if (ms_bFailed)
        return false;

    if (ms_WorkBufferPos == 0)
        return true;

    for (int32 i = 0; i < ms_WorkBufferPos; i++)
        ms_CheckSum += _ms_WorkBuffer[i];

    if (bWithChecksum)
    {
        // no room left for the checksum: write this buffer out first
        if (ms_WorkBufferPos > SAVE_WORK_BUFFER_SIZE - 4)
            SaveWorkBuffer(false);

        ms_WorkBuffer.GetPointer<UInt32>(ms_WorkBufferPos).Set(ms_CheckSum);
        ms_WorkBufferPos += 4;
    }

    {
        int32 amountWritten = CFileMgr::Write(ms_FileHandle, (char *)_ms_WorkBuffer, ms_WorkBufferPos);

        if (CFileMgr::GetErrorReadWrite(ms_FileHandle) || amountWritten != ms_WorkBufferPos)
        {
            // the load codes, on the save path too
            PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_WRITE_ERR);
            if (!CloseFile())
                PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_CLOSE_ERR);

            strncpy(ms_SaveFileNameJustSaved, ms_ValidSaveName, 259);
            ms_bFailed = true;
            return false;
        }

        ms_FilePos += amountWritten;
    }

    ms_WorkBufferPos = 0;

    return true;
}

bool CGenericGameStorage::_LoadDataFromWorkBuffer(void *pData, int32 SizeOfData)
{
    TotalLoadSize += SizeOfData;

    if (ms_bFailed)
        return false;

    if (UseDataFence)
        ReadDataFence();

    if (SizeOfData < 1)
        return true;

    if (ms_WorkBufferPos + SizeOfData > ms_WorkBufferSize)
    {
        int32 bufferSpaceLeft = SAVE_WORK_BUFFER_SIZE - ms_WorkBufferPos;

        bool lastUseDataFence = UseDataFence;
        UseDataFence = false;
        if (_LoadDataFromWorkBuffer(pData, bufferSpaceLeft) != true)
            return false;
        UseDataFence = lastUseDataFence;

        SizeOfData -= bufferSpaceLeft;
        pData = (uint8 *)pData + bufferSpaceLeft;

        if (LoadWorkBuffer() != true)
            return false;
    }

    memcpy(pData, &_ms_WorkBuffer[ms_WorkBufferPos], SizeOfData);
    ms_WorkBufferPos += SizeOfData;

    return true;
}

bool CGenericGameStorage::LoadWorkBuffer()
{
    UInt32 SizeOfData;

    if (ms_bFailed)
        return false;

    if (ms_FilePos + SAVE_WORK_BUFFER_SIZE > ms_FileSize)
        SizeOfData = ms_FileSize - ms_FilePos;
    else
        SizeOfData = SAVE_WORK_BUFFER_SIZE;

    if (SizeOfData == 0)
        return false;

    if (SizeOfData != align4bytes(SizeOfData))
        return false;

    {
        int32 AmountRead = CFileMgr::ReadBytes(ms_FileHandle, (char *)_ms_WorkBuffer, SizeOfData);
        ms_WorkBuffer.Initialize(_ms_WorkBuffer, SizeOfData);

        if (CFileMgr::GetErrorReadWrite(ms_FileHandle) || AmountRead != SizeOfData)
        {
            PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_READ_ERR);
            if (!CloseFile())
                PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_CLOSE_ERR);

            ms_bFailed = true;
            return false;
        }
    }

    ms_FilePos += SizeOfData;
    ms_WorkBufferSize = SizeOfData;
    ms_WorkBufferPos = 0;

    return true;
}

bool CGenericGameStorage::OpenFileForReading(char *FileName, UInt32 SlotNumber)
{
    if (FileName)
    {
        strcpy(ms_LoadFileName, FileName);

        if (FrontEndMenuManager.m_UseDebugScripts)
        {
            sprintf(ms_LoadFileNameWithPath, "%s%i%s", MarketingPCSaveFileName, SlotNumber + 1, ".b");
        }
#if !defined(INDOROLEPLAY_STANDALONE)
        else if (IsCloudSlot(SlotNumber) == true)
        {
            const char *rsID = GetRockstarID();
            sprintf(ms_LoadFileNameWithPath, "%s%i_%s%s", DefaultPCSaveFileName, SlotNumber + 1, rsID, ".b");
        }
#endif
        else
        {
            sprintf(ms_LoadFileNameWithPath, "%s%i%s", DefaultPCSaveFileName, SlotNumber + 1, ".b");
        }
    }

    CFileMgr::SetDirMyDocuments();

    ms_FileHandle = CFileMgr::OpenFile(ms_LoadFileName, "rb");

    CFileMgr::SetDir("");

    if (ms_FileHandle == 0)
    {
        PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_OPEN_ERR);
        return false;
    }

    ms_FileSize = CFileMgr::GetTotalSize(ms_FileHandle);

    ms_FilePos = 0;
    ms_WorkBufferPos = ms_WorkBufferSize = SAVE_WORK_BUFFER_SIZE;

    if (_ms_WorkBuffer == NULL)
    {
        _ms_WorkBuffer = new uint8[SAVE_WORK_BUFFER_SIZE + 1];
        ms_WorkBuffer.Initialize(_ms_WorkBuffer, SAVE_WORK_BUFFER_SIZE + 1);
    }

    return true;
}

bool CGenericGameStorage::OpenFileForWriting()
{
    ms_FileHandle = CFileMgr::OpenFile(ms_ValidSaveName, "wb");
    if (ms_FileHandle == 0)
    {
        PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_OPEN_ERR);
        return false;
    }

    ms_FilePos = 0;
    ms_WorkBufferPos = 0;

    if (_ms_WorkBuffer == NULL)
    {
        _ms_WorkBuffer = new uint8[SAVE_WORK_BUFFER_SIZE + 1];
        ms_WorkBuffer.Initialize(_ms_WorkBuffer, SAVE_WORK_BUFFER_SIZE + 1);
    }

    return true;
}

bool CGenericGameStorage::CloseFile()
{
    if (_ms_WorkBuffer)
    {
        delete[] _ms_WorkBuffer;
        _ms_WorkBuffer = NULL;
        ms_WorkBuffer.Reset();
    }

    return CFileMgr::CloseFile(ms_FileHandle) == 0;
}

bool CGenericGameStorage::CheckSlotDataValid(int SlotNumber, bool DeleteRwObjects)
{
    char fileName[260];

    PcSaveHelper.GenerateGameFilename(SlotNumber, fileName);

    if (CheckDataNotCorrupt(SlotNumber, fileName) == true)
    {
        if (DeleteRwObjects == true)
            CStreaming::DeleteAllRwObjects();
        return true;
    }

    PcSaveHelper.SetErrorCode(LOAD_NOT_SUCCESS_FILE_CORRUPT);
    return false;
}

static void MakeSaveNameSave(char *pName)
{
    while (*pName != '\0' && *pName != '\n')
    {
        if (*pName == '?')
            *pName = ' ';
        pName++;
    }
}

void CGenericGameStorage::MakeValidSaveName(int SlotNumber)
{
    char BuildSaveName[260];

    BuildSaveName[0] = '\0';

#if !defined(INDOROLEPLAY_STANDALONE)
    if (IsCloudSlot(SlotNumber) == true)
    {
        const char *rsID = GetRockstarID();
        sprintf(BuildSaveName, "%s%i_%s", DefaultPCSaveFileName, SlotNumber + 1, rsID);
    }
    else
#endif
    {
        sprintf(BuildSaveName, "%s%i", DefaultPCSaveFileName, SlotNumber + 1);
    }

    if (strlen(BuildSaveName) > 260 - 4)
        BuildSaveName[260 - 3] = '\0';

    strcat(BuildSaveName, ".b");

    strcpy(ms_ValidSaveName, BuildSaveName);

    MakeSaveNameSave(ms_ValidSaveName);
}

GxtChar *CGenericGameStorage::GetNameOfSavedGame(int SlotNumber)
{
    return ms_SlotFileName[SlotNumber];
}

uint32 CGenericGameStorage::GetCurrentVersionNumber()
{
    char versionStr[40];

    // a version is the key of "GTASA<n>"; this build saves version 4
    sprintf(versionStr, "GTASA%d", 4);

    return CKeyGen::GetKey(versionStr);
}

uint32 CGenericGameStorage::GetSavedVersionNumber(uint32 savedKey)
{
    char versionStr[40];

    for (int i = 0; i < 5; i++)
    {
        sprintf(versionStr, "GTASA%d", i);
        uint32 val = CKeyGen::GetKey(versionStr);  // unused: the test hashes the string again
        if (CKeyGen::GetKey(versionStr) == savedKey)
            return i;
    }

    return 0;
}

bool CGenericGameStorage::CheckDataNotCorrupt(int SlotNumber, char *FileName)
{
    int32 OurCheckSum = 0;
    int32 RealCheckSum;
    int32 i;
    bool bFailed = false;  // unused

    ms_bFailed = false;

    if (OpenFileForReading(FileName, SlotNumber) != true)
        return false;

    PcSaveHelper.SetErrorCode(NO_ERR_SUCCESS);

    while (LoadWorkBuffer() == true)
    {
        for (i = 0; i < ms_WorkBufferSize; i++)
            OurCheckSum += _ms_WorkBuffer[i];
    }

    // the file's last four bytes are the checksum of all the bytes before them: take them out of the sum
    if (PcSaveHelper.GetErrorCode() != NO_ERR_SUCCESS || ms_WorkBufferSize < 4)
    {
        CloseFile();
        return false;
    }
    {
        RealCheckSum = ms_WorkBuffer.Get<UInt32>(ms_WorkBufferSize - 4);

        for (i = 1; i <= 4; i++)
            OurCheckSum -= _ms_WorkBuffer[ms_WorkBufferSize - i];

        CloseFile();

        return OurCheckSum == RealCheckSum;
    }
}
