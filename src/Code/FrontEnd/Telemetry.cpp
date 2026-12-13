#include "Telemetry.h"
#include <stdio.h>
#include <string.h>
#include "MobileSettings.h"
#include "../Core/Stats.h"
#include "../Core/Timer.h"
#include "../Core/fileMgr.h"
#include "../../OSWrapper/OS_BASE/OS/OSFile.h"
#include "../../OSWrapper/OS_BASE/OS/OSTime.h"

#if !defined(INDOROLEPLAY_STANDALONE)
// HEADER-TEMP: declared in the social club / profile stats code and OS_AND/ANDSystem.cpp
extern "C" bool IsProfileStatsBusy();
void ProfileStatsSend(const char *data, int length);
void TelemetryDataSend(const char *name, const char *data);
void TelemetryDataFlush();
bool IsSCSignedIn();
#endif
const char *OS_SystemGetBuildinfo(int index);

// HEADER-TEMP: CStats members missing from the hand-written Stats.h
static float Stats_GetPercentageProgress() __asm__("_ZN6CStats21GetPercentageProgressEv");
static uint8 Stats_GetTimesMissionAttempted(UInt8 MissionNumber) __asm__("_ZN6CStats24GetTimesMissionAttemptedEh");

struct stProfileData
{
    enumTele type;
    int id;
    int index;
    union
    {
        int lastValue;
        float lastValuef;
    };
};

extern int MenuCounts[eMenuStatMax];

long long int firstStartTime;
const int ProfileDataCount = 406;
stProfileData ProfileData[ProfileDataCount];
int baseID = 1;

// The profile stats, in this order: progress, seconds played and missions passed, the menu counts, the first 33
// mobile settings, the 82 float stats (MAX_FLOAT_STATS, stat ids 0-81), then the integer stats 120-300 (ids 82-119
// have no entry: their slots are skipped and given no id). DoProfileStats walks the same layout.
void InitProfileData()
{
    int baseIndex = 0;

    if (firstStartTime == 0)
        firstStartTime = getUnixTime();

    for (int i = 0; i < 3; i++)
    {
        ProfileData[baseIndex + i].type = TeleStat;
        ProfileData[baseIndex + i].lastValue = 0;
        ProfileData[baseIndex + i].id = baseID + baseIndex + i;
    }
    baseIndex += 3;

    for (int i = 0; i < eMenuStatMax; i++)
    {
        ProfileData[baseIndex + i].type = TeleMenu;
        ProfileData[baseIndex + i].lastValue = 0;
        ProfileData[baseIndex + i].id = baseID + baseIndex + i;
    }
    baseIndex += eMenuStatMax;

    for (int i = 0; i < 33; i++)
    {
        ProfileData[baseIndex + i].type = TeleSetting;
        ProfileData[baseIndex + i].lastValue = 0;
        ProfileData[baseIndex + i].id = baseID + baseIndex + i;
    }
    baseIndex += 33;

    for (int i = 0; i < MAX_FLOAT_STATS; i++)
    {
        ProfileData[baseIndex + i].type = TeleStatFloat;
        ProfileData[baseIndex + i].lastValuef = 0.0f;
        ProfileData[baseIndex + i].id = baseID + baseIndex + i;
    }
    baseIndex += MAX_FLOAT_STATS;

    for (int i = 0; i < 38; i++)
        ProfileData[baseIndex + i].id = -1;
    baseIndex += 38;

    int skippedValues = 38;

    for (int i = 0; i < 181; i++)
    {
        ProfileData[baseIndex + i].type = TeleStat;
        ProfileData[baseIndex + i].lastValuef = 0.0f;
        ProfileData[baseIndex + i].id = baseID + baseIndex + i - skippedValues;
    }
}

template <typename T>
void ConvertToBytes(char *bytes, T value)
{
    bytes[0] = value >> 24;
    bytes[1] = value >> 16;
    bytes[2] = value >> 8;
    bytes[3] = value;
}

struct stProfileStats
{
    int Progress;
    int SecondsPlayed;
    int MissionsCompleted;
};

stProfileStats ProfileStats;
char statValue[65536];
int statValueLength;

template <typename T>
void AddStat(int index, T value, char dataType, bool isFloat)
{
    int id = ProfileData[index].id;
    char *data = &statValue[statValueLength];
    ConvertToBytes(data, id);
    data[4] = dataType;
    ConvertToBytes(data + 5, (int)value);
    statValueLength += 9;

    if (isFloat)
        ProfileData[index].lastValuef = value;
    else
        ProfileData[index].lastValue = value;
}

#if defined(INDOROLEPLAY_STANDALONE)
// Profile telemetry depends on Social Club and is deliberately unavailable in this profile.
void DoProfileStats()
{
}
#else
void DoProfileStats()
{
    if (IsProfileStatsBusy())
        return;

    statValueLength = 0;

    const bool WriteAllStats = false;

    for (int i = 0; i < ProfileDataCount; i++)
    {
        if (i == 0)
        {
            int progress = Stats_GetPercentageProgress() * 100.0f;
            if (ProfileData[i].lastValue != progress)
                AddStat(i, progress, 4, false);
        }
        else if (i == 1)
        {
            int numSeconds = CTimer::GetTimeInMilliseconds() / 1000;
            if (numSeconds != ProfileData[i].lastValue)
                AddStat(i, numSeconds, 4, false);
        }
        else if (i == 2)
        {
            int numMissionsCompleted = 0;
            for (int m = 0; m < 100; m++)
            {
                if (Stats_GetTimesMissionAttempted(m) == 0xff)  // CStats::RegisterMissionPassed's mark
                    numMissionsCompleted++;
            }
            if (numMissionsCompleted != ProfileData[i].lastValue)
                AddStat(i, numMissionsCompleted, 4, false);
        }
        else if (i < 30)
        {
            if (MenuCounts[i - 3] != ProfileData[i].lastValue)
                AddStat(i, MenuCounts[i - 3], 4, false);
        }
        else if (i < 63)
        {
            int setting = MobileSettings::Get((MobileSetting)(i - 30));
            if (setting != ProfileData[i].lastValue)
                AddStat(i, setting, 4, false);
        }
        else
        {
            // Redundant (the chain above already left i >= 63), but it is what keeps the range test below on i - 63:
            // InstCombine folds it away first, so `id >= 0` can't be folded against the `i < 63` branch any more.
            // The line table agrees: `int id` is one level deeper than the else, and the line between has no code.
            if (i >= 63)
            {
                int id = i - 63;
                if ((id >= 0 && id < MAX_FLOAT_STATS) || (id >= PEOPLE_KILLED_BY_OTHERS && id <= 300))
                {
                    float val = CStats::GetStatValue(id);
                    if (WriteAllStats || val != ProfileData[i].lastValuef)
                    {
                        // Data type 3 for the float stats, 4 (as everything else) for the integer ones
                        if (id < MAX_FLOAT_STATS)
                            AddStat(i, val, 3, true);
                        else
                            AddStat(i, val, 4, true);
                    }
                }
            }
        }
    }

    if (statValueLength > 0)
        ProfileStatsSend(statValue, statValueLength);
}
#endif

int DailyUse[30];
int TimeInBackground[30];
int currentDayindex;

void updateUsage(bool background)
{
    static long long int lastTime = 0;
    long long int curTime = getUnixTime();

    if (lastTime != 0)
    {
        int index = (curTime / (1000 * 60 * 60 * 24)) % 30;  // the day, in a ring of the last 30
        if (currentDayindex != index)
        {
            DailyUse[index] = 0;
            TimeInBackground[index] = 0;
            currentDayindex = index;
        }

        // No local for the difference in the DWARF, and its division is on line 0 (merged from both branches). The
        // (int) is the arm64 build's: its add takes the loaded value first, which an i64 add would swap
        if (background)
            TimeInBackground[index] += (int)((curTime - lastTime) / 1000);
        else
            DailyUse[index] += (int)((curTime - lastTime) / 1000);

        UpdateTelemetry();
    }

    lastTime = curTime;
}

long long int lastTelemetrySend;
char strforjson[5120];
unsigned int DelayBetweenSends = 7200000;
unsigned int OneTimeSend = 900000;

#if defined(INDOROLEPLAY_STANDALONE)
void Telemetry::SendTelemetry()
{
}
#else
void Telemetry::SendTelemetry()
{
    int len;
    long long int currTime = getUnixTime();
    long long int curTime = getUnixTime();
    int dayCount = (curTime - firstStartTime) / 86400000;
    int index;
    unsigned int totalTime = 0, timeInBackground = 0;

    if (dayCount >= 30)
    {
        for (int i = 0; i < 30; i++)
        {
            totalTime += DailyUse[i];
            timeInBackground += TimeInBackground[i];
        }
        totalTime /= 30;
        timeInBackground /= 30;
    }
    else
    {
        for (int i = 0; i <= dayCount; i++)
        {
            int newIndex = i;
            totalTime += DailyUse[newIndex];
            timeInBackground += TimeInBackground[newIndex];
        }
        totalTime /= dayCount + 1;
        timeInBackground /= dayCount + 1;
    }

    sprintf(strforjson, "{\"u\":%d,\"i\":%d}", totalTime, timeInBackground);
    TelemetryDataSend("usage", strforjson);

    const char *device = OS_SystemGetBuildinfo(0);
    sprintf(strforjson, "{\"and_%s_%s_%s\"}", OS_SystemGetBuildinfo(0), OS_SystemGetBuildinfo(1),
            OS_SystemGetBuildinfo(2));
    TelemetryDataSend("device", strforjson);

    TelemetryDataFlush();
}
#endif

unsigned int lastUpdateTime;

#if defined(INDOROLEPLAY_STANDALONE)
void EnterGameFromSC()
{
}
#else
void EnterGameFromSC()
{
    if (IsSCSignedIn() == true)
        lastUpdateTime = 0;
}
#endif

unsigned int lastUpdateProfilestatsTime;
unsigned int DelayBetweenProfilestats = 600000;

#if defined(INDOROLEPLAY_STANDALONE)
void UpdateTelemetry()
{
}
#else
void UpdateTelemetry()
{
    if (IsProfileStatsBusy())
        return;

    unsigned int curTime = OS_TimeMS();

    if (lastUpdateProfilestatsTime + DelayBetweenProfilestats < curTime)
    {
        DoProfileStats();
        lastUpdateProfilestatsTime = curTime;
    }
    // This order (the line table's columns) gives the same code as any other, but other block frequencies:
    // updateUsage, which inlines this, only allocates as the original with it
    else if (lastUpdateTime + DelayBetweenSends < curTime || curTime < lastUpdateTime || lastUpdateTime == 0 ||
             (curTime > OneTimeSend && lastUpdateTime < OneTimeSend))
    {
        Telemetry::SendTelemetry();
        lastUpdateTime = curTime;
    }
}
#endif

int MenuCounts[eMenuStatMax];
bool isDirty;

void AddMenuStat(MenuStat stat, int count)
{
    isDirty = true;
    MenuCounts[stat] += count;
}

void ClearMenuStats()
{
    memset(MenuCounts, 0, sizeof(MenuCounts));
}

char *telemFileName = "gtasatelem.set";
char teleheader[10] = "telemv001";
int teleVersion = 1;

void SaveMenuStats(OSFile statsFile)
{
    // original bug: clears the counts before writing them, so the file only ever holds zeros
    memset(MenuCounts, 0, sizeof(MenuCounts));
    int len = eMenuStatMax;
    OS_FileWrite(statsFile, &len, 4);
    OS_FileWrite(statsFile, MenuCounts, sizeof(MenuCounts));
}

void LoadMenuStats(OSFile statsFile)
{
    memset(MenuCounts, 0, sizeof(MenuCounts));
    int len = eMenuStatMax;
    CFileMgr::ReadNoEndian((u_native)statsFile, &len, 1);
    CFileMgr::ReadNoEndian((u_native)statsFile, MenuCounts, len);
}

void LoadMenuValues(OSFile statsFile)
{
}

void LoadOtherData(OSFile statsFile)
{
}

void SaveUsage(OSFile statsFile)
{
    OS_FileWrite(statsFile, "Usage", 6);
    long long int curTime = getUnixTime();
    OS_FileWrite(statsFile, &curTime, 8);
    OS_FileWrite(statsFile, &firstStartTime, 8);
    OS_FileWrite(statsFile, &currentDayindex, 4);
    OS_FileWrite(statsFile, DailyUse, sizeof(DailyUse));
    OS_FileWrite(statsFile, TimeInBackground, sizeof(TimeInBackground));
}

void LoadUsage(OSFile statsFile)
{
    char header[10];
    CFileMgr::ReadBytes((u_native)statsFile, header, 6);
    long long int curTime = getUnixTime();
    CFileMgr::ReadNoEndian((u_native)statsFile, &curTime, 1);
    CFileMgr::ReadNoEndian((u_native)statsFile, &firstStartTime, 1);
    CFileMgr::ReadNoEndian((u_native)statsFile, &currentDayindex, 1);
    // original bug: SaveUsage writes 30 days of each; reading 7 leaves TimeInBackground reading DailyUse's 8th-14th days
    CFileMgr::ReadNoEndian((u_native)statsFile, DailyUse, 7);
    CFileMgr::ReadNoEndian((u_native)statsFile, TimeInBackground, 7);
}

void SaveTelemetry()
{
    OSFile statsFile;

    if (OS_FileOpen(OSFDA_User, &statsFile, telemFileName, OSFAT_Write) != OSFE_NoError)
        return;

    OS_FileWrite(statsFile, teleheader, 10);
    OS_FileWrite(statsFile, &lastUpdateTime, 4);
    SaveMenuStats(statsFile);
    SaveUsage(statsFile);
    OS_FileClose(statsFile);
    isDirty = false;
}

void LoadTelemetry()
{
    OSFile statsFile;

    if (OS_FileOpen(OSFDA_User, &statsFile, telemFileName, OSFAT_Read) == OSFE_NoError)
    {
        char str[16];
        OS_FileRead(statsFile, str, 10);
        if (strcmp(str, "telemetry") == 0)
        {
            int len = eMenuStatMax;
            OS_FileRead(statsFile, &len, 4);
            OS_FileRead(statsFile, MenuCounts, len * 4);
        }
        else if (strncmp(str, "telemv", 6) == 0)
        {
            int version = 0;  // unused
            OS_FileRead(statsFile, &lastUpdateTime, 4);
            LoadMenuStats(statsFile);
            LoadUsage(statsFile);
        }
        else
            return;  // original bug: leaves the file open

        OS_FileClose(statsFile);
    }
}
