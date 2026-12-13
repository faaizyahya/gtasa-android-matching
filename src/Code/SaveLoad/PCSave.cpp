#include "pcsave.h"
#include "GenericGameStorage.h"
#include "../Core/fileMgr.h"
#include "../FrontEnd/CloudSaves.h"
#include "../FrontEnd/Frontend.h"
#include "../FrontEnd/MobileMenu.h"
#include "../Text/messages.h"
#include "../Text/text.h"
#include "../../OSWrapper/OS_BASE/OS/OSFile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

C_PcSave PcSaveHelper;
char DefaultPCSaveFileName[260] = "GTASAsf";
char MarketingPCSaveFileName[260] = "GTASAmf";
char TopLineEmptyFile[27] = "THIS FILE IS NOT VALID YET";
bool g_bSaving;

void C_PcSave::SetSaveDirectory(const char *pDirName)
{
    sprintf(DefaultPCSaveFileName, "%s\\%s", pDirName, "GTASAmf");
    sprintf(DefaultPCSaveFileName, "%s\\%s", pDirName, "GTASAsf");
}

Int8 C_PcSave::SaveSlot(int8 SlotNum, bool QuickSave)
{
    g_bSaving = true;
    CGenericGameStorage::MakeValidSaveName(SlotNum);
    PcSaveHelper.ErrorCode = NO_ERR_SUCCESS;
    CFileMgr::SetDirMyDocuments();

    if (!QuickSave)
        CGenericGameStorage::DoGameSpecificStuffBeforeSave();

    if (CGenericGameStorage::GenericSave(0) == true)
    {
        CFileMgr::SetDir("");

        if (IsSCCloudAvailable() == true && (SlotNum == 6 || SlotNum == 7))
        {
            OSFile FileHandle;
            if (OS_FileOpen(OSFDA_User, &FileHandle, CGenericGameStorage::ms_ValidSaveName, OSFAT_Read) == OSFE_NoError)
            {
                int fileSize = OS_FileSize(FileHandle);
                char *saveGameData = (char *)malloc(fileSize);
                OS_FileRead(FileHandle, saveGameData, fileSize);
                OS_FileClose(FileHandle);
                SaveGameToSCCloud(SlotNum - 6, saveGameData, fileSize);
                free(saveGameData);
            }
        }

        g_bSaving = false;
        return NO_ERR_SUCCESS;
    }

    // the error code that fits (unconfirmed: the callers only test for 0)
    CFileMgr::SetDir("");
    g_bSaving = false;
    return SAVE_NOT_SUCCESS_WRITE_ERR;
}

void C_PcSave::GenerateGameFilename(int SlotIndex, char *pString)
{
    if (FrontEndMenuManager.m_UseDebugScripts)
    {
        sprintf(pString, "%s%i%s", MarketingPCSaveFileName, SlotIndex + 1, ".b");
    }
#if !defined(INDOROLEPLAY_STANDALONE)
    else if (IsCloudSlot(SlotIndex) == true)
    {
        const char *rsID = GetRockstarID();
        sprintf(pString, "%s%i_%s%s", DefaultPCSaveFileName, SlotIndex + 1, rsID, ".b");
    }
#endif
    else
    {
        sprintf(pString, "%s%i%s", DefaultPCSaveFileName, SlotIndex + 1, ".b");
    }
}

void C_PcSave::PopulateSlotInfo()
{
    int SlotIndex;
    char FileToOpen[260];
    u_native FileHandle = 0;

    char *TextPointer;  // unused: in the DWARF with no location
    bool FileDataNotCorrupt = true;  // DWARF: const 1, unused
    GxtChar *TempCorruptedMessage;

    GxtChar MissionKeyUnicode[24];
    char *MissionKeyAscii;
    GxtChar *MissionText;

    char SlotTimeAndDateString[70];  // unused: in the DWARF with no location
    char *TempSaveDateMonth;  // unused: in the DWARF with no location

    PcSaveHelper.ErrorCode = NO_ERR_SUCCESS;

    for (SlotIndex = 0; SlotIndex < 9; SlotIndex++)
    {
        CGenericGameStorage::ms_Slots[SlotIndex] = SLOT_FREE;
        CGenericGameStorage::ms_SlotFileName[SlotIndex][0] = 0;
        CGenericGameStorage::ms_SlotSaveDate[SlotIndex][0] = 0;
    }

    for (SlotIndex = 0; SlotIndex < 9; SlotIndex++)
    {
        GenerateGameFilename(SlotIndex, FileToOpen);

        CFileMgr::SetDirMyDocuments();

        FileHandle = CFileMgr::OpenFile(FileToOpen, "rb");

        CSimpleVariablesSaveStructure slotData;
        char tag[5];  // unused: in the DWARF with no location

        if (FileHandle)
        {
            // past the first block's tag ("BLOCK")
            CFileMgr::Seek(FileHandle, 5, 0);
            CFileMgr::ReadEndian(FileHandle, &slotData, 1);
            int m_currentSlotVersionNumber = CGenericGameStorage::GetSavedVersionNumber(slotData.m_VersionNumber);
            if (m_currentSlotVersionNumber >= 2 && strncmp((char *)slotData.m_MissionName, TopLineEmptyFile, 26) != 0)
            {
                CGenericGameStorage::ms_Slots[SlotIndex] = SLOT_FILLED;

                memcpy(MissionKeyUnicode, slotData.m_MissionName, sizeof(MissionKeyUnicode));
                MissionKeyAscii = GxtCharToAscii(MissionKeyUnicode, 0);
                MissionText = TheText.Get(MissionKeyAscii);
                memcpy(CGenericGameStorage::ms_SlotFileName[SlotIndex], MissionText, 24 * sizeof(GxtChar));

                CGenericGameStorage::ms_SlotFileName[SlotIndex][24] = 0;
            }
            CFileMgr::CloseFile(FileHandle);
        }

        if (CGenericGameStorage::ms_Slots[SlotIndex] == SLOT_FILLED)
        {
            if (!CGenericGameStorage::CheckDataNotCorrupt(SlotIndex, FileToOpen))
            {
                TempCorruptedMessage = TheText.Get("FEC_SLC");
                CMessages::InsertNumberInString(TempCorruptedMessage, SlotIndex + 1, -1, -1, -1, -1, -1,
                                                CGenericGameStorage::ms_SlotFileName[SlotIndex]);
            }
        }
    }

    CFileMgr::SetDir("");
}

bool C_PcSave::DeleteSlot(int8 SlotNumber)
{
    PcSaveHelper.ErrorCode = NO_ERR_SUCCESS;

    char FileToUse[260];
    u_native FileHandle = 0;
    int AmountWritten = 0;  // DWARF: const 0, unused
    int AmountToGo = 300000;  // DWARF: const 300000, unused

    if (FrontEndMenuManager.m_UseDebugScripts)
    {
        sprintf(FileToUse, "%s%i.b", MarketingPCSaveFileName, SlotNumber + 1);
    }
#if !defined(INDOROLEPLAY_STANDALONE)
    else if (IsCloudSlot(SlotNumber) == true)
    {
        const char *rsID = GetRockstarID();
        sprintf(FileToUse, "%s%i_%s%s", DefaultPCSaveFileName, SlotNumber + 1, rsID, ".b");
    }
#endif
    else
    {
        sprintf(FileToUse, "%s%i.b", DefaultPCSaveFileName, SlotNumber + 1);
    }

    OS_FileDelete(OSFDA_User, FileToUse);

    FileHandle = CFileMgr::OpenFile(FileToUse, "rb");
    if (FileHandle)
    {
        CFileMgr::CloseFile(FileHandle);
        return false;
    }

    return true;
}
