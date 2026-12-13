#include "CloudSaves.h"
#include "Telemetry.h"
#include "../SaveLoad/GenericGameStorage.h"
#include "../SaveLoad/pcsave.h"
#include "../../OSWrapper/OS_BASE/OS/OSFile.h"
#include "../../OSWrapper/OS_BASE/OS/OSTime.h"
#include <string.h>

bool OS_ServiceAppCommand(const char *cmd, const char *args);
void SetupDataDownload();
void *AND_GetJNIFunc();
typedef void *(*JNIEnvFuncType)();
void SetJNEEnvFunc(JNIEnvFuncType func);
int OS_GetDeviceInfo(int index);
extern bool hasTouchScreen;

bool TempSignIn;
int NextCheckTime;

#if defined(INDOROLEPLAY_STANDALONE)
// The standalone gameplay profile does not contain Social Club. This is service availability,
// not an authentication result; no sign-in state is fabricated or queried.
bool IsSCCloudAvailable()
{
    return false;
}
bool IsSCCloudFree()
{
    return false;
}
void UpdateCloudSaves()
{
}
void AddSCCloudWatch()
{
}
bool NewSCCloudSaveAvailable(int)
{
    return false;
}
void SaveGameToSCCloud(int, const char *, int)
{
}
void SCCloudSaveStateUpdate()
{
}
#else
bool IsSCSignedIn();
bool IsSCCloudAvailable()
{
    if (NextCheckTime + 5000 < OS_TimeMS())
    {
        TempSignIn = IsSCSignedIn();

        NextCheckTime = OS_TimeMS();
    }
    return TempSignIn;
}

bool IsSCCloudFree()
{
    return cloudGetBufferPtr() == NULL;
}

// The two cloud saves live in save slots 6 and 7
void SaveSCCloudGameToDisk(int SlotNum, void *pSaveData, int nBytes)
{
    if (nBytes > 0)
    {
        char saveFilename[128];
        PcSaveHelper.GenerateGameFilename(SlotNum + 6, saveFilename);

        OSFile saveFile;
        if (OS_FileOpen(OSFDA_User, &saveFile, saveFilename, OSFAT_Write) == OSFE_NoError)
        {
            OS_FileWrite(saveFile, pSaveData, nBytes);
            OS_FileClose(saveFile);
        }
    }
}

// CloudSaveState: checking the cloud copies of save slots 0 and 1 in turn
enum
{
    CLOUDSAVE_INIT,
    CLOUDSAVE_CHECK0,
    CLOUDSAVE_DONE0,
    CLOUDSAVE_CHECKSTART0,
    CLOUDSAVE_DONECHECK0,
    CLOUDSAVE_CHECK1,
    CLOUDSAVE_DONE1,
    CLOUDSAVE_CHECKSTART1,
    CLOUDSAVE_DONECHECK1,
    CLOUDSAVE_IDLE,
};

int CloudSaveState;

void UpdateCloudSaves()
{
    static long long lastUpdateCheck;

    if (getUnixTime() >= lastUpdateCheck + 30)
    {
        if (IsSCCloudAvailable() && IsSCCloudFree() && CloudSaveState == CLOUDSAVE_IDLE)
        {
            CloudSaveState = CLOUDSAVE_CHECK0;
            lastUpdateCheck = getUnixTime();
        }
    }
}

cloudMod myCloudSaves[2];
const char *cloudFilename[2] = {"SaveGame0.save", "SaveGame1.save"};

void WriteCloudInfo()
{
    OSFile outFile;
    OSFileError err = OS_FileOpen(OSFDA_User, &outFile, "gtacloudsave.set", OSFAT_Write);
    if (err == OSFE_NoError)
    {
        OS_FileWrite(outFile, myCloudSaves, sizeof(myCloudSaves));
        OS_FileClose(outFile);
    }
}

bool isWatching;

void AddSCCloudWatch()
{
    static bool firstTime;

    if (!firstTime)
    {
        firstTime = true;

        OSFile inFile;
        OSFileError err = OS_FileOpen(OSFDA_User, &inFile, "gtacloudsave.set", OSFAT_Read);
        if (err == OSFE_NoError)
        {
            OS_FileRead(inFile, myCloudSaves, sizeof(myCloudSaves));
            OS_FileClose(inFile);
        }

        // A cloud slot without a good local copy (anything but SLOT_FILLED) forgets the cloud file's date, so the next
        // check downloads it again
        if (CGenericGameStorage::GetSlot(6) != SLOT_FILLED)
            memset(&myCloudSaves[0], 0, sizeof(cloudMod));
        if (CGenericGameStorage::GetSlot(7) != SLOT_FILLED)
            memset(&myCloudSaves[1], 0, sizeof(cloudMod));
    }

    if (!isWatching)
    {
        isWatching = true;
        cloudModAddWatch(cloudFilename[0]);
        cloudModAddWatch(cloudFilename[1]);
    }
}

// Starts checking the slot's cloud file when it changed since we last took it; the answer is always "no" for now
bool NewSCCloudSaveAvailable(int SlotNum)
{
    cloudMod *pMod = cloudModFind(cloudFilename[SlotNum]);
    if (pMod && (pMod->IsModified || (pMod->Date[0] && strcmp(pMod->Date, myCloudSaves[SlotNum].Date))))
    {
        if (CloudSaveState == CLOUDSAVE_IDLE)
        {
            CloudSaveState = SlotNum == 0 ? CLOUDSAVE_CHECK0 : CLOUDSAVE_CHECK1;

            cloudModReset(cloudFilename[SlotNum]);
        }
    }

    return false;
}

void SaveGameToSCCloud(int SlotNum, const char *saveGameData, int filesize)
{
    cloudStartUpload(cloudFilename[SlotNum], "multipart/form-data", saveGameData, filesize);
}

void OS_ApplicationPreinit()
{
    if (OS_ServiceAppCommand("IsAmazonBuild", "") == true)
        SetupDataDownload();

    SetJNEEnvFunc((JNIEnvFuncType)AND_GetJNIFunc());

    hasTouchScreen = OS_GetDeviceInfo(1) != 0;
}

void SCCloudSaveStateUpdate()
{
    if (!IsSCCloudAvailable())
        return;

    scmainUpdate();

    unsigned int lastTime;
    int currentSaveCheck;

    // For each slot: download the cloud file (CHECK), write it to its save slot (DONE), read its modification info
    // and remember it (DONECHECK); a slot with nothing to download ends the round. Nothing here sets the
    // CHECKSTART states.
    switch (CloudSaveState)
    {
    case CLOUDSAVE_INIT:
        CloudSaveState = CLOUDSAVE_CHECK0;
        break;
    case CLOUDSAVE_CHECK0:
        if (cloudStartDownload(cloudFilename[0]) == true)
            CloudSaveState = CLOUDSAVE_DONE0;
        break;
    case CLOUDSAVE_DONE0:
        if (!cloudIsBusy())
        {
            if (cloudGetBufferPtr())
            {
                void *data = cloudGetBufferPtr();
                int length = cloudGetBufferLen();
                SaveSCCloudGameToDisk(0, data, length);
                cloudGetFree();
                cloudStartCheckMod(cloudFilename[0]);
                CloudSaveState = CLOUDSAVE_DONECHECK0;
            }
            else
            {
                CloudSaveState = CLOUDSAVE_IDLE;
            }
        }
        break;
    case CLOUDSAVE_CHECKSTART0:
        if (!cloudIsBusy())
        {
            cloudStartCheckMod(cloudFilename[0]);
            CloudSaveState = CLOUDSAVE_DONECHECK0;
        }
        break;
    case CLOUDSAVE_DONECHECK0:
        if (!cloudIsBusy())
        {
            cloudMod *find = cloudModFind(cloudFilename[0]);
            if (find)
            {
                memcpy(&myCloudSaves[0], find, sizeof(cloudMod));
                WriteCloudInfo();
                PcSaveHelper.PopulateSlotInfo();
            }

            CloudSaveState = CLOUDSAVE_CHECK1;
        }
        break;
    case CLOUDSAVE_CHECK1:
        if (cloudStartDownload(cloudFilename[1]) == true)
            CloudSaveState = CLOUDSAVE_DONE1;
        break;
    case CLOUDSAVE_DONE1:
        if (!cloudIsBusy())
        {
            if (cloudGetBufferPtr())
            {
                void *data = cloudGetBufferPtr();
                int length = cloudGetBufferLen();
                SaveSCCloudGameToDisk(1, data, length);
                cloudGetFree();
                cloudStartCheckMod(cloudFilename[1]);
                CloudSaveState = CLOUDSAVE_DONECHECK1;
            }
            else
            {
                CloudSaveState = CLOUDSAVE_IDLE;
            }
        }
        break;
    case CLOUDSAVE_CHECKSTART1:
        if (!cloudIsBusy())
        {
            cloudStartCheckMod(cloudFilename[1]);
            CloudSaveState = CLOUDSAVE_DONECHECK1;
        }
        break;
    case CLOUDSAVE_DONECHECK1:
        if (!cloudIsBusy())
        {
            cloudMod *find = cloudModFind(cloudFilename[1]);
            if (find)
            {
                memcpy(&myCloudSaves[1], find, sizeof(cloudMod));
                WriteCloudInfo();
                PcSaveHelper.PopulateSlotInfo();
            }

            CloudSaveState = CLOUDSAVE_IDLE;
        }
        break;
    }
}
#endif

#if defined(INDOROLEPLAY_STANDALONE)
// Social Club JNI setup and its touch flag are unavailable in the standalone profile.
void OS_ApplicationPreinit()
{
    if (OS_ServiceAppCommand("IsAmazonBuild", "") == true)
        SetupDataDownload();
}
#endif
