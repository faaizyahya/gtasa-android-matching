#include "MobileMenu.h"
#include "AdjustableHUD.h"
#include "CloudSaves.h"
#include "Frontend.h"
#include "HID.h"
#include "HIDKeyboard.h"
#include "hud.h"
#include "loadingscreen.h"
#include "MobileMenuMap.h"
#include "MobileSettings.h"
#include "Radar.h"
#include "Telemetry.h"
#include "TouchInterface.h"
#include "Widget.h"
#include "../Animation/AnimManager.h"
#include "../Animation/CutsceneMgr.h"
#include "../Audio/AEAudioHardware.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/PC/GameAudioEvents.h"
#include "../Audio/RadioStations.h"
#include "../Control/entryexits.h"
#include "../Control/script.h"
#include "../Core/Camera.h"
#include "../Core/Debug.h"
#include "../Core/fileMgr.h"
#include "../Core/Game.h"
#include "../Core/General.h"
#include "../Core/localisation.h"
#include "../Core/Pad.h"
#include "../Core/player.h"
#include "../Core/Stats.h"
#include "../Core/Timer.h"
#include "../Maths/Maths.h"
#include "../Maths/Rect.h"
#include "../Maths/Vector2D.h"
#include "../Peds/Ped.h"
#include "../Peds/PlayerPed.h"
#include "../Renderer/color.h"
#include "../Renderer/font.h"
#include "../Renderer/sprite2d.h"
#include "../RwStuff/handy.h"
#include "../SaveLoad/GenericGameStorage.h"
#include "../SaveLoad/pcsave.h"
#include "../skeleton/skeleton.h"
#include "../Text/messages.h"
#include "../Text/text.h"
#include "../../OSWrapper/OS_BASE/LIB/LIBArray.h"
#include "../../OSWrapper/OS_BASE/LIB/LIBInput.h"
#include "../../OSWrapper/OS_BASE/LIB/LIBZipFile.h"
#include "../../OSWrapper/OS_BASE/OS/OSFile.h"
#include "../../OSWrapper/OS_BASE/OS/OSKeyboard.h"
#include "../../OSWrapper/OS_BASE/OS/OSSystem.h"
#include "../../OSWrapper/OS_BASE/OS/OSThread.h"
#include "../../OSWrapper/OS_BASE/OS/OSTime.h"
#include "../../RWMBR/SDK/driver/mbr/drvmodel.h"
#include "../../RWMBR/SDK/src/plcore/baimmedi.h"
#include "../../RWMBR/SDK/src/texdb/batexdb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// name ours, not the original's (unconfirmed): the menus draw in a virtual space MENU_HEIGHT high, centred on the
// screen (MenuToScreen, ScreenToMenu)
#define MENU_WIDTH 640.0f
#define MENU_HEIGHT 480.0f
#define MENU_HALF_WIDTH 320.0f
#define MENU_HALF_HEIGHT 240.0f
#define MENU_SCREEN_MARGIN 12.5f  // the right-hand buttons' distance from the screen's right edge
#define NUM_CHAR_ARTWORKS 8  // the menu_char%d textures
#define CHAR_ART_COUNTDOWN 5.0f  // each artwork's time on screen, at the countdown's rate

// defined in other units (MobileMenuImpl.cpp, GameState.cpp, the OS_AND service glue, ...); where the original
// declared them is unconfirmed
bool OS_ServiceAppCommand(const char *cmd, const char *args);
int OS_ServiceAppCommandValue(const char *cmd, const char *args);
void SetAndroidPaused(int paused);
#if !defined(INDOROLEPLAY_STANDALONE)
void EnterSocialCLub();
#endif
extern "C" bool SigningOutfromApp;
extern "C" bool hasTouchScreen;
void CachePlayerControls();
#if !defined(INDOROLEPLAY_STANDALONE)
extern "C" int GetCloudUploadResult();
#endif
void Menu_ApplyAudioSettings();
void Menu_ApplyLanguage();
bool Menu_DeleteSlot(int slot);
void Menu_PopulateSaves(bool ForceUpdate);
extern "C" bool ForceGermanBuild;
extern eSaveTypes SaveGameStateType;
extern "C" int skipFrame;
bool Menu_LoadSlot(int slot);
bool Menu_IsPlayingGame(bool);
void Menu_DrawLoadScreen(bool, int);
void Menu_SwitchOffToGame();
void OS_ServiceRateApp(const char *appId);
void Menu_SwitchOnFromGame();
void Menu_RetryMission();
void DefinedState2d();
extern "C" int AllowMissionReplay;
OSPointingDevice OS_PointerGetType(int deviceIndex);
int emu_IsAltRenderTarget();
void emu_FlushAltRenderTarget();
void Menu_SaveSettings();
void Menu_NewGame();
long long OS_FileGetDate(OSFileDataArea area, const char *filename);

void SetupDataDownload();

bool xboxSaveCheck;
unsigned int startDownloadTime;
#if defined(INDOROLEPLAY_STANDALONE)
bool UseCloudSaves = false;
#else
bool UseCloudSaves = true;
#endif
int GameToSKip;
bool IsWaitingForCloud;

void SCSetCurrentLangauge(const char *lang)
{
    OS_ServiceAppCommand("SetLocale", lang);
}

struct downloadFileSt
{
    char *name;
    unsigned int size;
    bool isDownloaded;
    int percentDownloaded;
};

downloadFileSt AmazonDownloadFilenames[12] = {
    {(char *)"And1.obb", 0x049353b5, false, 0},  {(char *)"And1a.obb", 0x05ea4767, false, 0},
    {(char *)"And1b.obb", 0x04879443, false, 0}, {(char *)"And1c.obb", 0x155b67d1, false, 0},
    {(char *)"And1d.obb", 0x084e3605, false, 0}, {(char *)"And2.obb", 0x19bf96d6, false, 0},
    {(char *)"And3.obb", 0x10d63052, false, 0},  {(char *)"And4.obb", 0x00c50088, false, 0},
    {(char *)"And5.obb", 0x056d0190, false, 0},  {(char *)"And6.obb", 0x10e630a2, false, 0},
    {(char *)"And7.obb", 0x122fafeb, false, 0},  {(char *)"And8.obb", 0x1d3d0847, false, 0},
};
int DownloadFileCount;
static int currentDownloadFile = -1;
unsigned int TotalDownloadSizeMB;
unsigned int TotalDownloadPayloadMB;
unsigned int TotalSizeDownloadedMB;
bool ForceDownloadSkip;
bool needsAmazonDownload;

bool NeedsAmazonDownload()
{
    if (OS_ServiceAppCommand("IsAmazonBuild", ""))
    {
        if (DownloadFileCount == 0)
            SetupDataDownload();
        return TotalDownloadSizeMB != 0 && needsAmazonDownload;
    }
    return false;
}

bool AllowNagScreen()
{
    return !OS_ServiceAppCommand("IsAmazonBuild", "");
}

bool IsFileDownloaded(int index)
{
    OSFile file;
    OSFileError err = OS_FileOpen(OSFDA_Storage, &file, AmazonDownloadFilenames[index].name, OSFAT_Read);
    if (err == OSFE_NoError)
    {
        int size = OS_FileSize(file);
        OS_FileClose(file);
        if (size == AmazonDownloadFilenames[index].size)
            return true;
    }
    return false;
}

void SetupDataDownload()
{
    DownloadFileCount = 12;
    TotalDownloadSizeMB = 0;
    TotalDownloadPayloadMB = 0;
    TotalSizeDownloadedMB = 0;
    char arg[64];
    for (int i = 0; i < DownloadFileCount; i++)
    {
        sprintf(arg, "%s;%d", AmazonDownloadFilenames[i].name, AmazonDownloadFilenames[i].size);
        if (OS_ServiceAppCommand("IsDownloaded", arg))
            AmazonDownloadFilenames[i].isDownloaded = true;
        TotalDownloadPayloadMB += (AmazonDownloadFilenames[i].size >> 20) + 1;
        if (!AmazonDownloadFilenames[i].isDownloaded)
        {
            needsAmazonDownload = true;
            TotalDownloadSizeMB += (AmazonDownloadFilenames[i].size >> 20) + 1;
        }
        else
            TotalSizeDownloadedMB += (AmazonDownloadFilenames[i].size >> 20) + 1;
    }
}

char *GetDownloadFilename(int index)
{
    if (DownloadFileCount == 0)
        SetupDataDownload();
    if (index < DownloadFileCount)
        return AmazonDownloadFilenames[index].name;
    return NULL;
}

bool UseHiDetailPlayer()
{
    return false;
}

void AddAmazonFiles(bool loadTexdb)
{
    ZIPFile *zip;
    if (DownloadFileCount == 0)
        SetupDataDownload();
    if (NeedsAmazonDownload())
        return;
    for (int i = 0; i < DownloadFileCount; i++)
    {
        char *fn = GetDownloadFilename(i);
        if (fn)
        {
            zip = ZIP_FileCreate(fn);
            if (zip)
                ZIP_AddStorage(zip);
        }
    }
    if (loadTexdb)
    {
        TextureDatabaseRuntime::Load("mobile", false, DF_Default);
        TextureDatabaseRuntime::Load("txd", false, DF_Default);
        TextureDatabaseRuntime::Load("gta3", false, DF_Default);
        TextureDatabaseRuntime::Load("gta_int", false, DF_Default);
        TextureDatabaseRuntime::Load("cutscene", false, DF_Default);
        TextureDatabaseRuntime::Load("player", false, DF_PVR);
        TextureDatabaseRuntime::Load("menu", false, DF_PVR);
    }
}

unsigned int sizeDownloadedMB;
int CurrentDownloadingError;

// Follows the current file's download (the app's GetDownloadState: 1 in progress, 2 finished, anything else failed,
// kept as error 4 or else 3), updating the menu's progress every 5 seconds
unsigned int DownloadThread(void *data)
{
    int sizeleft;
    int downloadState = 0;
    int lastDownloadBytes = 0;
    sizeDownloadedMB = 0;
    unsigned int startTime = OS_TimeMS();
    while (true)
    {
        downloadState = OS_ServiceAppCommandValue("GetDownloadState", "");
        if (downloadState == 1)
        {
            sizeDownloadedMB = OS_ServiceAppCommandValue("GetDownloadBytes", "") / (1024 * 1024);
            int downloadPercent = (TotalSizeDownloadedMB + sizeDownloadedMB) * 100 / TotalDownloadPayloadMB;
            if (downloadPercent > 100)
                downloadPercent = 100;
            gMobileMenu.UpdateDownload(downloadPercent, false);
            OS_ThreadSleep(5000);
        }
        else if (downloadState == 2)
        {
            char arg[64];
            sprintf(arg, "%s;%d", AmazonDownloadFilenames[currentDownloadFile].name,
                    AmazonDownloadFilenames[currentDownloadFile].size);
            if (OS_ServiceAppCommand("IsDownloaded", arg))
            {
                TotalSizeDownloadedMB += sizeDownloadedMB;
                AmazonDownloadFilenames[currentDownloadFile].isDownloaded = true;
            }
            break;
        }
        else
        {
            CurrentDownloadingError = downloadState == 4 ? 4 : 3;
            break;
        }
    }
    currentDownloadFile = -1;
    return 1;
}

// Asks the app to download the file and waits (spinning) for the download to start before following it in a thread
void StartDownload(int index)
{
    char arg[128];
    sprintf(arg, "%s", AmazonDownloadFilenames[index].name);
    OS_ServiceAppCommand("Download", arg);
    unsigned int startTime = OS_TimeMS();
    while (true)
    {
        int downloadState = OS_ServiceAppCommandValue("GetDownloadState", "");
        unsigned int curTime = OS_TimeMS();
        if (downloadState != 0)
        {
            OS_ThreadLaunch(DownloadThread, NULL, 1, "DownloadThread", 0, OSTP_NORMAL);
            break;
        }
    }
}

// Downloads the missing data files one at a time; true while there is still something to download (or an error)
bool ProcessDataDownload()
{
    if (CurrentDownloadingError)
    {
        int networkStatus = OS_ServiceAppCommandValue("GetNetworkState", "");
        return true;
    }
    if (currentDownloadFile != -1)
        return true;
    for (int i = 0; i < DownloadFileCount; i++)
    {
        if (!AmazonDownloadFilenames[i].isDownloaded)
        {
            currentDownloadFile = i;
            StartDownload(i);
            break;
        }
    }
    if (currentDownloadFile != -1)
        return true;
    gMobileMenu.UpdateDownload(100, true);
    needsAmazonDownload = false;
    AddAmazonFiles(true);
    AudioEngine.Initialise();
    return false;
}

int lastDevice;
float mapModeOpacity;
int lastSaveForResume = -1;

CVector2D MenuToScreen(const CVector2D &coord)
{
    return CVector2D(SCREEN_WIDTH * 0.5f + (coord.x - MENU_HALF_WIDTH) * SCREEN_HEIGHT / MENU_HEIGHT,
                     coord.y * SCREEN_HEIGHT / MENU_HEIGHT);
}

CVector2D ScreenToMenu(const CVector2D &coord)
{
    return CVector2D((coord.x * MENU_HEIGHT - SCREEN_WIDTH * MENU_HALF_HEIGHT) / SCREEN_HEIGHT + MENU_HALF_WIDTH,
                     coord.y * MENU_HEIGHT / SCREEN_HEIGHT);
}

bool VectorInBox(CVector2D toCheck, CVector2D ul, CVector2D lr)
{
    return toCheck.x >= ul.x && toCheck.x <= lr.x && toCheck.y >= ul.y && toCheck.y <= lr.y;
}

RwTexture *GetTexture(const char *name)
{
    RwTexture *ret = TextureDatabaseRuntime::GetTexture(name);
    ret->refCount++;
    return ret;
}

void DestroyTexture(RwTexture *&tex)
{
    if (tex)
    {
        RwTextureDestroy(tex);
        tex = NULL;
    }
}

inline float Clamp(float a, float x, float y)
{
    return a < x ? x : (a > y ? y : a);
}

bool PointerClicked()
{
    if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
        return OS_TimeMS() - gMobileMenu.pointerPress[lastDevice] < 200;
    return false;
}

static float fLastAnalogTime;

bool PS3MenuActive()
{
    return false;
}

bool SelectPressed()
{
    if (CHID::Implements(HID_MAPPING_MENU_ACCEPT))
        return CHID::IsReleased(HID_MAPPING_MENU_ACCEPT);
    return false;
}

bool BackPressed()
{
    if (gMobileMenu.pointerMode && gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
    {
        // the back button DrawBack draws in the bottom right corner, with some margin
        float virtualX =
            ScreenToMenu(CVector2D(SCREEN_WIDTH - MAX(SCREEN_WIDTH * 0.0f, MENU_SCREEN_MARGIN), 0.0f)).x + 16.0f;

        float fBottomY =
            MIN(ScreenToMenu(CVector2D(0.0f, SCREEN_HEIGHT - SCREEN_HEIGHT * 0.0f)).y + 10.0f, MENU_HEIGHT);

        if (VectorInBox(gMobileMenu.pointerCoords[lastDevice], CVector2D(virtualX - 100.0f, fBottomY - 50.0f),
                        CVector2D(virtualX, fBottomY)))
            return true;
    }
    if (LIB_KeyboardState(KK_ESCAPE) == OSPS_ButtonReleased)
        return true;
    if (CHID::Implements(HID_MAPPING_MENU_BACK) && CHID::IsReleased(HID_MAPPING_MENU_BACK))
        return true;
    return false;
}

bool UpPressed()
{
    if (CHID::Implements(HID_MAPPING_MENU_UP) || CHID::Implements(HID_MAPPING_PED_MOVE_Y))
    {
        if (CHID::IsReleased(HID_MAPPING_MENU_UP))
            return true;
        if (CHID::IsPressedNegative(HID_MAPPING_PED_MOVE_Y) && OS_TimeAccurate() - fLastAnalogTime > 0.25)
        {
            fLastAnalogTime = OS_TimeAccurate();
            return true;
        }
    }
    return false;
}

bool DownPressed()
{
    if (CHID::Implements(HID_MAPPING_MENU_DOWN) || CHID::Implements(HID_MAPPING_PED_MOVE_Y))
    {
        if (CHID::IsReleased(HID_MAPPING_MENU_DOWN))
            return true;
        if (CHID::IsPressedPositive(HID_MAPPING_PED_MOVE_Y) && OS_TimeAccurate() - fLastAnalogTime > 0.25)
        {
            fLastAnalogTime = OS_TimeAccurate();
            return true;
        }
    }
    return false;
}

bool LeftPressed()
{
    if (CHID::Implements(HID_MAPPING_MENU_LEFT) || CHID::Implements(HID_MAPPING_PED_MOVE_X))
    {
        if (CHID::IsReleased(HID_MAPPING_MENU_LEFT))
            return true;
        if (CHID::IsPressedNegative(HID_MAPPING_PED_MOVE_X) && OS_TimeAccurate() - fLastAnalogTime > 0.25)
        {
            fLastAnalogTime = OS_TimeAccurate();
            return true;
        }
    }
    return false;
}

bool RightPressed()
{
    if (CHID::Implements(HID_MAPPING_MENU_RIGHT) || CHID::Implements(HID_MAPPING_PED_MOVE_X))
    {
        if (CHID::IsReleased(HID_MAPPING_MENU_RIGHT))
            return true;
        if (CHID::IsPressedPositive(HID_MAPPING_PED_MOVE_X) && OS_TimeAccurate() - fLastAnalogTime > 0.25)
        {
            fLastAnalogTime = OS_TimeAccurate();
            return true;
        }
    }
    return false;
}

bool UpHeld()
{
    if (CHID::Implements(HID_MAPPING_MENU_UP) || CHID::Implements(HID_MAPPING_PED_MOVE_Y))
    {
        if (CHID::IsPressed(HID_MAPPING_MENU_UP, NULL) || CHID::IsPressedNegative(HID_MAPPING_PED_MOVE_Y))
            return true;
    }
    return false;
}

bool DownHeld()
{
    if (CHID::Implements(HID_MAPPING_MENU_DOWN) || CHID::Implements(HID_MAPPING_PED_MOVE_Y))
    {
        if (CHID::IsPressed(HID_MAPPING_MENU_DOWN, NULL) || CHID::IsPressedPositive(HID_MAPPING_PED_MOVE_Y))
            return true;
    }
    return false;
}

bool LeftHeld()
{
    if (CHID::Implements(HID_MAPPING_MENU_LEFT) || CHID::Implements(HID_MAPPING_PED_MOVE_X))
    {
        if (CHID::IsPressed(HID_MAPPING_MENU_LEFT, NULL) || CHID::IsPressedNegative(HID_MAPPING_PED_MOVE_X))
            return true;
    }
    return false;
}

bool RightHeld()
{
    if (CHID::Implements(HID_MAPPING_MENU_RIGHT) || CHID::Implements(HID_MAPPING_PED_MOVE_X))
    {
        if (CHID::IsPressed(HID_MAPPING_MENU_RIGHT, NULL) || CHID::IsPressedPositive(HID_MAPPING_PED_MOVE_X))
            return true;
    }
    return false;
}

bool ScrollUpHeld()
{
    return CHID::IsPressedNegative(HID_MAPPING_LOOK_Y);
}

bool ScrollDownHeld()
{
    return CHID::IsPressedPositive(HID_MAPPING_LOOK_Y);
}

bool ScrollLeftHeld()
{
    return CHID::IsPressedNegative(HID_MAPPING_LOOK_X);
}

bool ScrollRightHeld()
{
    return CHID::IsPressedPositive(HID_MAPPING_LOOK_X);
}

void PlayNavSound()
{
    if (NeedsAmazonDownload())
        return;
    AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_HIGHLIGHT, 0.0f, 1.0f);
}

void PlaySelectSound()
{
    if (NeedsAmazonDownload())
        return;
    AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_SELECT, 0.0f, 1.0f);
}

void PlayBackSound()
{
    if (NeedsAmazonDownload())
        return;
    AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_BACK, 0.0f, 1.0f);
}

void PlayErrorSound()
{
    if (NeedsAmazonDownload())
        return;
    AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_ERROR, 0.0f, 1.0f);
}

bool IsDownloadBack;

// from the DWARF (MobileMenu.cpp:678): how fast a screen fades in, in opacity per second
const float menuFadeSpeed = 5.0f;

MenuScreen::MenuScreen(bool _hasBack)
{
    hasBack = _hasBack;
    arrowTex = GetTexture("menu_selector");
    opacity = 0.0f;
}

MenuScreen::~MenuScreen()
{
    DestroyTexture(arrowTex);
}

void MenuScreen::Update(float deltaTime)
{
    if (opacity < 1.0f)
    {
        opacity += deltaTime * menuFadeSpeed;
        if (opacity > 1.0f)
            opacity = 1.0f;
    }
}

float GetTitleSafeFontTop()
{
    float ySize = SCREEN_HEIGHT * 1.35f / MENU_HEIGHT;
    CFont::SetScale(ySize);

    return ScreenToMenu(CVector2D(0.0f, SCREEN_HEIGHT - SCREEN_HEIGHT * 0.0f - CFont::GetHeight(false))).y;
}

void MenuScreen::DrawBack(bool showAcceptButton)
{
    float virtualX = ScreenToMenu(CVector2D(SCREEN_WIDTH - MAX(SCREEN_WIDTH * 0.0f, MENU_SCREEN_MARGIN), 0.0f)).x;

    float atY = GetTitleSafeFontTop() < 440.5f ? GetTitleSafeFontTop() : 440.5f;

    bool down = false;

    if (gMobileMenu.pointerMode && VectorInBox(gMobileMenu.pointerCoords[lastDevice], CVector2D(virtualX - 120.0f, atY),
                                               CVector2D(virtualX, atY + 27.0f)))
        down = gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown;

    CVector2D lr;

    if (IsDownloadBack)
        lr = DrawText("EXIT", TA_Right, 0, down ? CRGBA(240, 240, 240, 255) : CRGBA(255, 255, 255, 255), true,
                      CVector2D(virtualX - 120.0f, atY), CVector2D(120.0f, 27.0f), false);
    else
        lr = DrawText("FEDS_TB", TA_Right, 0, down ? CRGBA(240, 240, 240, 255) : CRGBA(255, 255, 255, 255), true,
                      CVector2D(virtualX - 120.0f, atY), CVector2D(120.0f, 27.0f), false);

    if (CHID::Implements(HID_MAPPING_MENU_BACK) && CHID::GetInputType() != HID_INPUT_TYPE_KEYBOARD)
    {
        CVector2D vecUVul(0.0f, 0.0f);
        CVector2D vecUVlr(1.0f, 1.0f);

        // the sprite declared in the conditions here: the DWARF has each in a block of its own
        if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_BACK, &vecUVul, &vecUVlr))
            DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, atY + 5.0f),
                       CVector2D(lr.x - 5.0f, atY + 25.0f), vecUVul, vecUVlr);
    }
    else
    {
        CVector2D arrowUL(lr.x - 32.0f, atY + 4.0f);
        CVector2D arrowLR(lr.x - 4.0f, atY + 23.0f);

        CVector2D coords[4] = {
            CVector2D(arrowLR.x, arrowUL.y),
            CVector2D(arrowLR.x, arrowLR.y),
            CVector2D(arrowUL.x, arrowUL.y),
            CVector2D(arrowUL.x, arrowLR.y),
        };

        CVector2D stdUVs[4] = {
            CVector2D(0.0f, 0.0f),
            CVector2D(1.0f, 0.0f),
            CVector2D(0.0f, 1.0f),
            CVector2D(1.0f, 1.0f),
        };

        CRGBA cols[4] = {
            CRGBA(255, 255, 255, 255),
            CRGBA(255, 255, 255, 255),
            CRGBA(255, 255, 255, 255),
            CRGBA(255, 255, 255, 255),
        };

        DrawSprite(arrowTex, coords, stdUVs, cols, false);
    }

    if (CHID::Implements(HID_MAPPING_MENU_ACCEPT) && CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD && showAcceptButton)
    {
        CVector2D vecUVul(0.0f, 0.0f);
        CVector2D vecUVlr(1.0f, 1.0f);

        if (gMobileMenu.isMapMode)
        {
            if (!CTheScripts::HideAllFrontEndMapBlips && !CTheScripts::bPlayerIsOffTheMap)
            {
                lr = DrawText(gMobileMenu.waypoint_blip ? "FEH_REM" : "FEH_WAY", TA_Right, 0, CRGBA(255, 255, 255, 255),
                              true, CVector2D(virtualX - 90.0f, atY - 25.0f), CVector2D(90.0f, 27.0f), false);

                CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_ACCEPT, &vecUVul, &vecUVlr);
                if (pSprite)
                    DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, atY - 20.0f),
                               CVector2D(lr.x - 5.0f, atY), vecUVul, vecUVlr);
            }
        }
        else
        {
            lr = DrawText("FEH_SEL", TA_Right, 0, CRGBA(255, 255, 255, 255), true,
                          CVector2D(virtualX - 120.0f, atY - 25.0f), CVector2D(120.0f, 27.0f), false);

            CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_ACCEPT, &vecUVul, &vecUVlr);
            if (pSprite)
                DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, atY - 20.0f),
                           CVector2D(lr.x - 5.0f, atY), vecUVul, vecUVlr);
        }
    }

    if (gMobileMenu.isMapMode && mapModeOpacity == 1.0f && CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD &&
        CHID::Implements(HID_MAPPING_MAP_ZOOM_IN) && CHID::Implements(HID_MAPPING_MAP_ZOOM_OUT))
    {
        lr = DrawText("FEI_ZOO", TA_Right, 0, CRGBA(255, 255, 255, 255), true, CVector2D(virtualX - 120.0f, 20.0f),
                      CVector2D(120.0f, 27.0f), false);

        CVector2D vecUVul(0.0f, 0.0f);
        CVector2D vecUVlr(1.0f, 1.0f);

        if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MAP_ZOOM_OUT, &vecUVul, &vecUVlr))
            DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, 25.0f),
                       CVector2D(lr.x - 5.0f, 45.0f), vecUVul, vecUVlr);

        if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MAP_ZOOM_IN, &vecUVul, &vecUVlr))
            DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 45.0f, 25.0f),
                       CVector2D(lr.x - 25.0f, 45.0f), vecUVul, vecUVlr);
    }
}

void MenuScreen::Render(int stackPos)
{
    if (hasBack)
        DrawBack(true);
}

void MenuScreen::PushScreen(MenuScreen *toPush, bool immediate)
{
    if (gMobileMenu.screenStack.n())
        toPush->SetPreviousScreen(gMobileMenu.screenStack.Last());
    gMobileMenu.AddScreen(toPush, immediate);
}

void MenuScreen::PopScreen(bool immediate)
{
    if (gMobileMenu.screenStack.n() >= 2)
        gMobileMenu.screenStack[gMobileMenu.screenStack.n() - 2]->SetPreviousScreen(
            gMobileMenu.screenStack[gMobileMenu.screenStack.n() - 1]);
    gMobileMenu.RemoveTopScreen(immediate, false);
}

void MenuScreen::DrawQuad(CVector2D ul, CVector2D lr, CRGBA *col)
{
    // the corners spelled out, not a loop (the DWARF has no counter, the line table a line each)
    col[0].alpha *= opacity;
    col[1].alpha *= opacity;
    col[2].alpha *= opacity;
    col[3].alpha *= opacity;
    MobileMenu::DrawQuad(MenuToScreen(ul), MenuToScreen(lr), col);
}

void MenuScreen::DrawQuad(CVector2D ul, CVector2D lr, CRGBA col)
{
    col.alpha *= opacity;
    CRGBA cols[4] = {col, col, col, col};
    MobileMenu::DrawQuad(MenuToScreen(ul), MenuToScreen(lr), cols);
}

void MenuScreen::DrawQuad(CVector2D *coords, CRGBA *col)
{
    col[0].alpha *= opacity;
    col[1].alpha *= opacity;
    col[2].alpha *= opacity;
    col[3].alpha *= opacity;

    coords[0] = MenuToScreen(coords[0]);
    coords[1] = MenuToScreen(coords[1]);
    coords[2] = MenuToScreen(coords[2]);
    coords[3] = MenuToScreen(coords[3]);
    MobileMenu::DrawQuad(coords, col);
}

void MenuScreen::DrawSprite(RwTexture *texture, CVector2D *coords, CVector2D *uvs, CRGBA *col, bool ignoreOpacity)
{
    if (!ignoreOpacity)
    {
        col[0].alpha *= opacity;
        col[1].alpha *= opacity;
        col[2].alpha *= opacity;
        col[3].alpha *= opacity;
    }

    coords[0] = MenuToScreen(coords[0]);
    coords[1] = MenuToScreen(coords[1]);
    coords[2] = MenuToScreen(coords[2]);
    coords[3] = MenuToScreen(coords[3]);

    MobileMenu::DrawSprite(texture, coords, uvs, col);
}

void MenuScreen::DrawSprite(RwTexture *texture, CRGBA col, CVector2D ul, CVector2D lr, CVector2D uv1, CVector2D uv2)
{
    col.alpha *= opacity;
    MobileMenu::DrawSprite(texture, col, MenuToScreen(ul), MenuToScreen(lr), uv1, uv2);
}

void MenuScreen::DrawSprite(RwTexture *texture, CRGBA col, CVector2D ul, CVector2D lr, bool ignoreOpacity)
{
    if (!ignoreOpacity)
        col.alpha *= opacity;
    MobileMenu::DrawSprite(texture, col, MenuToScreen(ul), MenuToScreen(lr));
}

bool MenuScreen::DoesTextWrap(GxtChar *text, int style, CVector2D bounds)
{
    CFont::SetFontStyle(style);

    float ySize = bounds.y * 0.05f * SCREEN_HEIGHT / MENU_HEIGHT;
    bounds.x = bounds.x * SCREEN_WIDTH / DEFAULT_HUD_WIDTH;
    CFont::SetScale(ySize);
    CFont::SetWrapx(SCREEN_WIDTH);

    float width = CFont::GetStringWidth(text, true, false);
    return width > bounds.x;
}

CVector2D MenuScreen::DrawTextDirect(GxtChar *text, TextAlign alignment, int style, CRGBA color, bool shadow,
                                     CVector2D position, CVector2D bounds, bool wrap, int *pnLines)
{
    if (shadow)
    {
        CFont::SetDropColor(CRGBA(0, 0, 0, color.alpha * opacity));
        CFont::SetEdge(1);
    }
    else
    {
        CFont::SetDropColor(CRGBA(0, 0, 0, 0));
        CFont::SetEdge(0);
    }
    CFont::SetColor(CRGBA(color.red, color.green, color.blue, color.alpha * opacity));
    CFont::SetFontStyle(style);

    float ySize = bounds.y * 0.05f * SCREEN_HEIGHT / MENU_HEIGHT;
    bounds.x = bounds.x * SCREEN_HEIGHT / MENU_HEIGHT;
    CFont::SetScale(ySize);

    float width = CFont::GetStringWidth(text, true, false);

    float fInitialHeight = CFont::GetHeight(false);

    if (width > bounds.x)
    {
        if (!wrap)
        {
            ySize *= bounds.x / width;
            CFont::SetScale(ySize);

            position.y += (fInitialHeight - CFont::GetHeight(false)) * 0.5f;
            width = bounds.x;
        }
    }
    else
        wrap = false;

    CVector2D convertedPos = MenuToScreen(position);

    if (wrap)
        CFont::SetWrapx(convertedPos.x + bounds.x);
    else
        CFont::SetWrapx(SCREEN_WIDTH);

    float screenWidth = OS_ScreenGetWidth();
    switch (alignment)
    {
    case TA_Center:
        screenWidth -= width;
        convertedPos.x = screenWidth * 0.5f;
        break;
    case TA_Right:
        convertedPos.x += bounds.x - width - 0.5f;
        break;
    }

    if (pnLines)
        *pnLines = CFont::GetNumberLines(convertedPos.x, convertedPos.y, text);

    if (color.alpha)
        CFont::PrintString(convertedPos.x, convertedPos.y, text);

    // Both ScreenToMenu calls are inlined at the return's line, after the two locals' (the arm64 DWARF)
    CVector2D convBackLeft(convertedPos);
    CVector2D convBackRight(convertedPos.x + width, convertedPos.y);

    return CVector2D(ScreenToMenu(convBackLeft).x, ScreenToMenu(convBackRight).x);
}

CVector2D MenuScreen::DrawText(const char *tag, TextAlign alignment, int style, CRGBA color, bool shadow,
                               CVector2D position, CVector2D bounds, bool wrap)
{
    return DrawTextDirect(TheText.Get(tag), alignment, style, color, shadow, position, bounds, wrap, NULL);
}

CVector2D MenuScreen::DrawText(GxtChar *pString, TextAlign alignment, int style, CRGBA color, bool shadow,
                               CVector2D position, CVector2D bounds, bool wrap)
{
    return DrawTextDirect(pString, alignment, style, color, shadow, position, bounds, wrap, NULL);
}

void MenuScreen::DrawSlider(CVector2D ul, CVector2D lr, float percent, bool nub, uint8 alpha, bool isStat)
{
    const CVector2D sliderXY = lr - ul;
    const CVector2D sliderSize(sliderXY.x, sliderXY.y);

    float mid1Size = sliderXY.y;
    float mid2Size = sliderXY.x - sliderXY.y;

    float propSize = sliderXY.y / sliderXY.x;
    float fullPercent1 = Clamp(percent / propSize, 0.0f, 1.0f);
    float fullPercent2 = Clamp((percent - propSize) / (1.0f - 2.0f * propSize), 0.0f, 1.0f);
    float fullPercent3 = Clamp((percent - (1.0f - propSize)) / propSize, 0.0f, 1.0f);

    if (fullPercent1 != 0.0f)
        DrawSprite(gMobileMenu.sliderFull, CRGBA(255, 255, 255, alpha), ul,
                   CVector2D(ul.x + mid1Size * fullPercent1, ul.y + mid1Size), CVector2D(0.0f, 0.0f),
                   CVector2D(fullPercent1 * 0.2, 1.0f));

    if (fullPercent2 != 0.0f)
        DrawSprite(gMobileMenu.sliderFull, CRGBA(255, 255, 255, alpha), CVector2D(ul.x + mid1Size, ul.y),
                   CVector2D(ul.x + mid1Size + (mid2Size - mid1Size) * fullPercent2, ul.y + mid1Size),
                   CVector2D(0.2f, 0.0f), CVector2D(fullPercent2 * 0.6f + 0.2f, 1.0f));

    if (fullPercent3 != 0.0f)
        DrawSprite(gMobileMenu.sliderFull, CRGBA(255, 255, 255, alpha), CVector2D(ul.x + mid2Size, ul.y),
                   CVector2D(ul.x + mid2Size + (sliderXY.x - mid2Size) * fullPercent3, ul.y + mid1Size),
                   CVector2D(0.8f, 0.0f), CVector2D(fullPercent3 * 0.2f + 0.8f, 1.0f));

    if (fullPercent1 != 1.0f)
        DrawSprite(gMobileMenu.sliderEmpty, CRGBA(255, 255, 255, alpha),
                   CVector2D(ul.x + mid1Size * fullPercent1, ul.y), CVector2D(ul.x + mid1Size, ul.y + mid1Size),
                   CVector2D(fullPercent1 * 0.2f, 0.0f), CVector2D(0.2f, 1.0f));

    if (fullPercent2 != 1.0f)
        DrawSprite(gMobileMenu.sliderEmpty, CRGBA(255, 255, 255, alpha),
                   CVector2D(ul.x + mid1Size + (mid2Size - mid1Size) * fullPercent2, ul.y),
                   CVector2D(ul.x + mid2Size, ul.y + mid1Size), CVector2D(fullPercent2 * 0.6f + 0.2, 0.0f),
                   CVector2D(0.8f, 1.0f));

    if (fullPercent3 != 1.0f)
        DrawSprite(gMobileMenu.sliderEmpty, CRGBA(255, 255, 255, alpha),
                   CVector2D(ul.x + mid2Size + (sliderXY.x - mid2Size) * fullPercent3, ul.y),
                   CVector2D(ul.x + sliderXY.x, ul.y + mid1Size), CVector2D(fullPercent3 * 0.2f + 0.8f, 0.0f),
                   CVector2D(1.0f, 1.0f));

    {
        char buffer[32];
        GxtChar gxtBuffer[32];
        sprintf(buffer, "%d%%", (int)(percent * 100.0f));
        AsciiToGxtChar(buffer, gxtBuffer);

        float percentRightAlpha = Clamp((1.0f - fullPercent2) * 5.0f, 0.0f, 1.0f);
        if (percentRightAlpha != 0.0f)
            DrawTextDirect(gxtBuffer, TA_Right, 1, CRGBA(240, 240, 240, percentRightAlpha * alpha), false,
                           CVector2D(ul.x + 4.0f, ul.y + 3.0f), CVector2D(sliderXY.x - 8.0f, sliderXY.y - 5.0f), false,
                           NULL);

        float percentLeftAlpha = 1.0f - percentRightAlpha;
        if (percentLeftAlpha != 0.0f)
            DrawTextDirect(gxtBuffer, TA_Left, 1, CRGBA(0, 0, 0, percentLeftAlpha * alpha), false,
                           CVector2D(ul.x + 4.0f, ul.y + 3.0f), CVector2D(sliderXY.x - 8.0f, sliderXY.y - 5.0f), false,
                           NULL);
    }

    CFont::RenderFontBuffer();

    if (nub)
    {
        float sliderNubMinX = ul.x;
        float sliderNubMaxX = ul.x + sliderXY.x - mid1Size;
        float sliderX = (sliderNubMaxX - sliderNubMinX) * percent + sliderNubMinX;

        DrawSprite(gMobileMenu.sliderNub, CRGBA(255, 255, 255, alpha), CVector2D(sliderX, ul.y),
                   CVector2D(sliderX + mid1Size, ul.y + mid1Size), false);
    }
}

void MenuScreen::OnBack()
{
    PopScreen(false);
}

static bool bInputDialogActive;

class SelectScreen : public MenuScreen
{
protected:
    const char *titleTag;

public:
    struct MenuSelection
    {
        const char *tag;
        MenuSelection(const char *tag)
            : tag(tag)
        {
        }
        virtual ~MenuSelection() {}
        virtual void Render(SelectScreen *fromScreen, CVector2D location, CVector2D bounds, float selectAlpha)
        {
            // the text's top: centred on the row, a little higher (and taller) when selected
            float midY = location.y + bounds.y * 0.5f - 8.0f - selectAlpha;

            const float textSizeX = bounds.x * GetTextPercent();
            fromScreen->DrawTextDirect(GetTitle(), TA_Left, 2, GetColor(), true, CVector2D(location.x, midY),
                                       CVector2D(textSizeX, selectAlpha * 2.0f + 16.0f), false, NULL);
        }
        virtual float GetTextPercent() { return 0.6f; }
        virtual CRGBA GetColor() { return CRGBA(255, 255, 255, 255); }
        virtual GxtChar *GetTitle()
        {
            // the Social Club item says sign out once signed in
            if (!strcmp(tag, "MOB_SCI"))
                return TheText.Get(IsSCCloudAvailable() ? "MOB_SCO" : "MOB_SCI");
            return TheText.Get(tag);
        }
        // defined here in the original (MobileMenu.cpp:1438) but never emitted, so the body is unconfirmed; being
        // inline, it leaves the class without a key function, and every use emits its vtable as the original did
        virtual void HandleInput(SelectScreen *, float) {}
        virtual void SetDefault() {}
        virtual void Deselected() {}
    };

protected:
    OSArray<SelectScreen::MenuSelection *> items;
    OSArray<float> selected;
    int selectedItem;
    bool renderLastAtBottom;
    virtual float GetMenuLeft()
    {
        float fTitleSafe = ScreenToMenu(CVector2D(RsGlobal.screenWidth * 0.0f, 0.0f)).x;
        return MAX(fTitleSafe, 20.0f);
    }
    virtual float GetMenuRight()
    {
        float fTitleSafe = ScreenToMenu(CVector2D(RsGlobal.screenWidth - RsGlobal.screenWidth * 0.0f, 0.0f)).x;
        return MIN(fTitleSafe, 630.0f);
    }
    virtual bool LoopSelections() { return true; }
    SelectScreen(const char *title, bool hasBack)
        : MenuScreen(hasBack),
          titleTag(title),
          selectedItem(0),
          renderLastAtBottom(false)
    {
    }
    virtual ~SelectScreen()
    {
        for (unsigned int i = 0; i < items.n(); i++)
            delete items[i];
    }
    void AddItem(SelectScreen::MenuSelection *toAdd)
    {
        items.Add(toAdd);
        selected.Add(0.0f);
    }
    void RemoveAllItems() { items.Clear(); }
    static void OnTelemetrySend(SelectScreen *, int32);
#if !defined(INDOROLEPLAY_STANDALONE)
    static void OnSocialClub(SelectScreen *screen, int32 data)
    {
        AddMenuStat(eSocialClub, 1);
        SetAndroidPaused(1);
        SigningOutfromApp = true;
        IsSCCloudAvailable();
        EnterSocialCLub();
    }
#endif
    static void OnRestoreDefaults(SelectScreen *screen, int32 data)
    {
        if (!strcmp(screen->titleTag, "FEH_LOA"))
            AddMenuStat(eGameRestoreDefaults, 1);
        else if (!strcmp(screen->titleTag, "FEC_RED"))
            AddMenuStat(eRedefineControlsRestoreDefaults, 1);
        else if (!strcmp(screen->titleTag, "FEH_DIS"))
            AddMenuStat(eDisplayRestoreDefaults, 1);
        else if (!strcmp(screen->titleTag, "FEH_AUD"))
            AddMenuStat(eAudioRestoreDefaults, 1);

        for (int i = 0; i < screen->items.n(); i++)
            screen->items[i]->SetDefault();
    }

public:
    virtual void Update(float deltaTime)
    {
        if (hasBack && BackPressed() == true)
        {
            OnBack();
            PlayBackSound();
            return;
        }

        if (items.n() != 0)
        {
            if (DownPressed() == true)
            {
                if (LoopSelections() == true)
                    selectedItem = (selectedItem + 1) % items.n();
                else
                    selectedItem = CMaths::Min(selectedItem + 1, items.n() - 1);
                PlayNavSound();
            }

            if (UpPressed())
            {
                if (LoopSelections() == true)
                    selectedItem = (selectedItem + items.n() - 1) % items.n();
                else
                    selectedItem = CMaths::Max(selectedItem - 1, 0);
                PlayNavSound();
            }

            if (selectedItem != -1)
                selected[selectedItem] += deltaTime * 2.0f;

            for (int i = 0; i < selected.n(); i++)
                selected[i] = Clamp(selected[i] - deltaTime * 0.5f, 0.0f, 0.4f);

            if (gMobileMenu.pointerMode && gMobileMenu.pointerState[lastDevice] != OSPS_ButtonDown)
            {
                int highlighted = -1;
                float yCoord = GetStartY() + GetScrollY();
                for (int i = 0; i < items.n(); i++)
                {
                    float ySize = GetYSize(i);

                    if (i == items.n() - 1 && renderLastAtBottom && i < 8)
                        yCoord = GetEndY() - ySize * 1.5f;

                    bool bInsideScissor = true;

                    CRect RectScissor = GetScissorRect();
                    if (RectScissor != CRect(0.0f, 0.0f, 0.0f, 0.0f))
                    {
                        if (yCoord + GetYSize(i) * 0.5f < RectScissor.bottom * (MENU_HEIGHT / OS_ScreenGetHeight()) ||
                            yCoord + GetYSize(i) * 0.5f > RectScissor.top * (MENU_HEIGHT / OS_ScreenGetHeight()))
                            bInsideScissor = false;
                    }

                    if (!IsScrolling() && bInsideScissor)
                    {
                        if (VectorInBox(gMobileMenu.pointerCoords[lastDevice], CVector2D(GetMenuLeft(), yCoord),
                                        CVector2D(GetMenuRight(), yCoord + ySize)))
                            highlighted = i;
                    }
                    yCoord += ySize;
                }

                if (gMobileMenu.pointerMode && selectedItem != highlighted)
                {
                    if (highlighted != -1)
                    {
                        PlayNavSound();
                        if (selectedItem != -1)
                            items[selectedItem]->Deselected();
                    }
                    selectedItem = highlighted;

                    if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
                        gMobileMenu.pointerState[lastDevice] = OSPS_ButtonUp;
                }
            }
        }

        MenuScreen::Update(deltaTime);

        if (items.n() != 0)
        {
            if (selectedItem != -1)
                items[selectedItem]->HandleInput(this, deltaTime);
        }
    }
    virtual float GetScrollY() { return 0.0f; }
    virtual float GetStartY() { return 70.0f; }
    virtual float GetYSize(int item) { return (GetEndY() - GetStartY()) / (items.n() > 9 ? (float)items.n() : 9.0f); }
    virtual float GetEndY() { return 430.0f; }
    virtual CRect GetScissorRect() { return CRect(0.0f, 0.0f, 0.0f, 0.0f); }
    virtual bool IsScrolling() { return false; }
    int GetSelectedItem();
    virtual void Render(int stackPos)
    {
        DrawText(titleTag, TA_Left, 0, CRGBA(240, 240, 240, 255), true, CVector2D(GetMenuLeft(), 30.0f),
                 CVector2D(GetMenuRight() - GetMenuLeft(), 38.0f), false);

        CFont::RenderFontBuffer();

        CRect RectScissor = GetScissorRect();
        CWidget::SetScissor(RectScissor);

        float yCoord = GetStartY() + GetScrollY();
        for (int i = 0; i < items.n(); i++)
        {
            float ySize = GetYSize(i);

            if (i == items.n() - 1 && renderLastAtBottom && i < 8)
                yCoord = GetEndY() - ySize * 1.5f;

            // while the text input dialog is up, only the selected item shows, pulsing
            float fDialogAlpha = 1.0f;

            if (bInputDialogActive == true)
                fDialogAlpha = i == selectedItem ? (sinf(OS_TimeAccurate() * 4.0) + 1.0f) * 0.5f * 0.67f + 0.33f : 0.0f;

            if (selected[i] != 0.0f)
            {
                CRGBA colors[4] = {
                    CRGBA(240, 240, 240, fDialogAlpha * (selected[i] * 255.0f)),
                    CRGBA(240, 240, 240, fDialogAlpha * (selected[i] * 255.0f)),
                    CRGBA(240, 240, 240, fDialogAlpha * (selected[i] * 127.0f)),
                    CRGBA(240, 240, 240, fDialogAlpha * (selected[i] * 127.0f)),
                };
                DrawQuad(CVector2D(GetMenuLeft() - 5.0f, yCoord + 4.0f),
                         CVector2D(GetMenuRight(), yCoord + ySize - 4.0f), colors);
            }

            items[i]->Render(this, CVector2D(GetMenuLeft(), yCoord),
                             CVector2D(GetMenuRight() - GetMenuLeft() - 10.0f, ySize), i == selectedItem ? 1.0f : 0.0f);

            yCoord += ySize;
        }

        CFont::RenderFontBuffer();
        RectScissor = CRect(0.0f, 0.0f, 0.0f, 0.0f);
        CWidget::SetScissor(RectScissor);

        MenuScreen::Render(stackPos);
    }
    struct SettingSelection : public SelectScreen::MenuSelection
    {
        MobileSetting forSetting;
        float curMoveReq;
        float sliderX1;
        float sliderX2;
        bool sliding;
        SettingSelection(MobileSetting setting)
            : MenuSelection(MobileSettings::GetName(setting))
        {
            forSetting = setting;
            curMoveReq = 0.0f;
            sliderX1 = 0.0f;
            sliderX2 = 0.0f;
            sliding = false;
        }
        virtual void Deselected()
        {
            if (sliding)
            {
                sliding = false;
                PlaySelectSound();
            }
        }
        virtual void Render(SelectScreen *fromScreen, CVector2D location, CVector2D bounds, float selectAlpha)
        {
            MenuSelection::Render(fromScreen, location, bounds, selectAlpha);

            float midY = location.y + bounds.y * 0.5f;
            // the value (or slider) fills the row right of the title's 60%
            const float textSizeX = bounds.x * 0.6f;

            switch (MobileSettings::GetType(forSetting))
            {
            case MST_Toggle:
                if (MobileSettings::IsValid(forSetting))
                    fromScreen->DrawText(MobileSettings::GetValueName(forSetting), TA_Right, 2,
                                         CRGBA(240, 240, 240, 255), true,
                                         CVector2D(location.x + textSizeX, midY - 8.0f - selectAlpha),
                                         CVector2D(bounds.x - textSizeX, selectAlpha * 2.0f + 16.0f), false);
                break;
            case MST_Range:
            {
                float minValue = MobileSettings::GetMin(forSetting);
                float maxValue = MobileSettings::GetMax(forSetting);
                float curValue = MobileSettings::Get(forSetting);

                CVector2D ul(location.x + textSizeX, midY - 9.0f);
                CVector2D lr(location.x + bounds.x, midY + 9.0f);

                fromScreen->DrawSlider(ul, lr, Clamp((curValue - minValue) / (maxValue - minValue), 0.0f, 1.0f), true,
                                       255, false);

                sliderX1 = ul.x;
                sliderX2 = lr.x;
                break;
            }
            }
        }
        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            static bool WaitingForScreenRecordingResponse;
            const bool isRange = MobileSettings::GetType(forSetting) == MST_Range;

            bool changed = false;
            if (isRange)
            {
                // held left or right moves the value by 20 steps a second
                float moveReq = 0.0f;
                if (LeftHeld())
                    moveReq = -1.0f;
                if (RightHeld())
                    moveReq = 1.0f;

                if (moveReq != 0.0f && curMoveReq == 0.0f)
                    PlaySelectSound();

                curMoveReq += moveReq * deltaTime * 20.0f;

                while (curMoveReq > 1.0f)
                {
                    if (MobileSettings::Get(forSetting) != MobileSettings::GetMax(forSetting))
                        MobileSettings::Set(forSetting, MobileSettings::Get(forSetting) + 1);
                    curMoveReq -= 1.0f;
                    changed = true;
                }

                while (curMoveReq < -1.0f)
                {
                    if (MobileSettings::Get(forSetting) != MobileSettings::GetMin(forSetting))
                        MobileSettings::Set(forSetting, MobileSettings::Get(forSetting) - 1);
                    curMoveReq += 1.0f;
                    changed = true;
                }

                if (gMobileMenu.pointerMode)
                {
                    // where the pointer is along the slider Render last drew, 0 to 1
                    float mouseLerp = (gMobileMenu.pointerCoords[lastDevice].x - sliderX1) / (sliderX2 - sliderX1);

                    if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonPressed && mouseLerp > 0.0f &&
                        mouseLerp < 1.0f)
                    {
                        sliding = true;
                        PlaySelectSound();
                    }

                    if (sliding)
                    {
                        mouseLerp = Clamp(mouseLerp, 0.0f, 1.0f);
                        if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown)
                        {
                            int newValue = MobileSettings::GetMin(forSetting) +
                                           (int)(mouseLerp * (MobileSettings::GetMax(forSetting) -
                                                              MobileSettings::GetMin(forSetting)));
                            if (newValue != MobileSettings::Get(forSetting))
                            {
                                MobileSettings::Set(forSetting, newValue);
                                changed = true;
                            }
                        }
                        else if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
                            Deselected();
                    }
                }
                else if (sliding)
                    sliding = false;
            }
            else
            {
                if (SelectPressed() || RightPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
                {
                    MobileSettings::Toggle(forSetting);
                    PlaySelectSound();
                    changed = true;
                }

                if (LeftPressed() == true)
                {
                    // the previous value, wrapping round to the last
                    int prevSetting = MobileSettings::Get(forSetting) - 1;
                    if (prevSetting < MobileSettings::GetMin(forSetting))
                        prevSetting = MobileSettings::GetMax(forSetting);
                    MobileSettings::Set(forSetting, prevSetting);
                    PlaySelectSound();
                    changed = true;
                }
            }

            if (changed == true)
            {
                switch (forSetting)
                {
                case MS_DefaultStation:
                    AudioEngine.RetuneRadio(MobileSettings::Get(MS_DefaultStation));
                    break;
                case MS_TouchLayout:
                    CTouchInterface::SetupLayoutObjects();
                    break;
                case MS_SFXVolume:
                case MS_MusicVolume:
                    Menu_ApplyAudioSettings();
                    break;
                case MS_HRTF:
                    AEAudioHardware.SetHRTF(MobileSettings::Get(forSetting));
                    break;
                }
            }

            if (WaitingForScreenRecordingResponse)
            {
                // the screen recording permission check (iOS's ReplayKit) isn't in this build: the setting goes off
                bool hasPremission;
                MobileSettings::Set(MS_ReplayKit, 0);
                WaitingForScreenRecordingResponse = false;
            }
        }
        virtual void SetDefault()
        {
            MobileSettings::SetDefault(forSetting);
            if (forSetting == MS_TouchLayout)
                CTouchInterface::SetupLayoutObjects();
        }
    };
    struct ActionSelection : public SelectScreen::MenuSelection
    {
        void (*OnSelect)(SelectScreen *, int32);
        int data;
        ActionSelection(const char *tag, void (*onSelect)(SelectScreen *, int32), int data)
            : MenuSelection(tag),
              OnSelect(onSelect),
              data(data)
        {
        }
        virtual float GetTextPercent() { return 1.0f; }
        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (SelectPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                PlaySelectSound();
                OnSelect(fromScreen, data);
            }
        }
    };
};

// A menu with one of the eight character artworks on its left: every 10 seconds (charCountdown) the next one fades
// in, its three panels one after another in an order panelFlip picks
class CharSelectScreen : public SelectScreen
{
protected:
    RwTexture *curCharTex;
    RwTexture *newCharTex;
    float charCountdown;
    int panelFlip;
    virtual float GetMenuLeft() { return 245.0f; }
    CharSelectScreen(const char *title, bool hasBack)
        : SelectScreen(title, hasBack),
          curCharTex(GetCharTex()),
          newCharTex(NULL)
    {
        do
        {
            DestroyTexture(newCharTex);
            newCharTex = GetCharTex();
        } while (newCharTex == curCharTex);
        charCountdown = CHAR_ART_COUNTDOWN;
        panelFlip = rand() % 3;
    }
    RwTexture *GetCharTex()
    {
        char buffer[256];
        sprintf(buffer, "menu_char%d", rand() % NUM_CHAR_ARTWORKS);
        RwTexture *ret = GetTexture(buffer);
        return ret;
    }

public:
    virtual void Update(float deltaTime)
    {
        charCountdown -= deltaTime * 0.5f;
        if (charCountdown < 0.0f)
        {
            panelFlip = rand() % 3;
            charCountdown = CHAR_ART_COUNTDOWN;
            DestroyTexture(curCharTex);
            curCharTex = newCharTex;
            newCharTex = NULL;
            do
            {
                DestroyTexture(newCharTex);
                newCharTex = GetCharTex();
            } while (newCharTex == curCharTex);
        }
        SelectScreen::Update(deltaTime);
    }
    virtual void Render(int stackPos)
    {
        float pieceAlphas[3][3] = {
            {
                Clamp((charCountdown - 1.0f) * 2.0f, 0.0f, 1.0f),
                Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
                Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
            },
            {
                Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                Clamp((charCountdown - 1.0f) * 2.0f, 0.0f, 1.0f),
                Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
            },
            {
                Clamp((charCountdown - 1.0f) * 2.0f, 0.0f, 1.0f),
                Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
            },
        };

        float pieceU[3][4] = {
            {0.0f, 0.55f, 0.0f, 0.506f},
            {0.55f, 0.706f, 0.506f, 0.653f},
            {0.706f, 1.0f, 0.653f, 1.0f},
        };

        CVector2D startXY(23.0f, 15.0f);
        CVector2D sizeXY(200.0f, 447.0f);

        for (int i = 0; i < 3; i++)
        {
            float curAlpha = MIN(pieceAlphas[panelFlip][i] * 4.0f, 1.0f);
            float newAlpha =
                pieceAlphas[panelFlip][i] > 0.25f ? 1.0f - (pieceAlphas[panelFlip][i] / 0.8f - 0.25f) : 1.0f;

            for (int j = 0; j < 2; j++)
            {
                CRGBA color(255, 255, 255, (j == 0 ? curAlpha : newAlpha) * 255.0f);
                CRGBA colors[4] = {
                    color,
                    color,
                    color,
                    color,
                };

                CVector2D coords[4] = {
                    startXY + CVector2D(pieceU[i][0] * sizeXY.x, 0.0f),
                    startXY + CVector2D(pieceU[i][1] * sizeXY.x, 0.0f),
                    startXY + CVector2D(pieceU[i][2] * sizeXY.x, sizeXY.y),
                    startXY + CVector2D(pieceU[i][3] * sizeXY.x, sizeXY.y),
                };

                CVector2D uvs[4] = {
                    CVector2D(pieceU[i][0], 0.0f),
                    CVector2D(pieceU[i][1], 0.0f),
                    CVector2D(pieceU[i][2], 1.0f),
                    CVector2D(pieceU[i][3], 1.0f),
                };

                if (colors[0].alpha != 0)
                    DrawSprite(j == 0 ? curCharTex : newCharTex, coords, uvs, colors, false);
            }
        }

        SelectScreen::Render(stackPos);
    }
};

class ConfirmationScreen : public CharSelectScreen
{
    const char *subtitle;

public:
    ConfirmationScreen(const char *title, const char *subtitle, bool hasBack)
        : CharSelectScreen(title, hasBack)
    {
        this->subtitle = subtitle;
    }
    virtual void Render(int stackPos)
    {
        CharSelectScreen::Render(stackPos);
        DrawText(subtitle, TA_Left, 1, CRGBA(240, 240, 240, 255), true, CVector2D(GetMenuLeft(), 70.0f),
                 CVector2D(630.0f - GetMenuLeft(), 18.0f), true);
    }
    virtual float GetStartY() { return 140.0f; }
};

class YesNoScreen : public ConfirmationScreen
{
    void (*yesFunc)(void *);
    void *yesData;
    void (*noFunc)(void *);

public:
    static void NoFunc(SelectScreen *screen, int data)
    {
        YesNoScreen *nScreen = (YesNoScreen *)screen;
        if (nScreen->noFunc)
        {
            // read before PopScreen, which deletes the screen
            void (*callFunc)(void *) = nScreen->noFunc;
            PopScreen(false);
            callFunc(NULL);
        }
        else
            PopScreen(false);
    }
    static void YesFunc(SelectScreen *screen, int data)
    {
        YesNoScreen *yScreen = (YesNoScreen *)screen;
        void (*callFunc)(void *) = yScreen->yesFunc;
        void *callData = yScreen->yesData;
        PopScreen(false);
        callFunc(callData);
    }
    YesNoScreen(const char *title, const char *subtitle, void (*yesFunc)(void *), void *yesData, void (*noFunc)(void *),
                bool hasBack = true)
        : ConfirmationScreen(title, subtitle, hasBack)
    {
        this->yesFunc = yesFunc;
        this->yesData = yesData;
        this->noFunc = noFunc;
        CachePlayerControls();
        AddItem(new ActionSelection("FEM_NO", NoFunc, 0));
        AddItem(new ActionSelection("FEM_YES", YesFunc, 0));
    }
    virtual void Render(int stackPos)
    {
        ConfirmationScreen::Render(stackPos);
        if (!hasBack && CHID::Implements(HID_MAPPING_MENU_ACCEPT) == true &&
            CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD)
        {
            float virtualX =
                ScreenToMenu(
                    CVector2D(RsGlobal.screenWidth - MAX(RsGlobal.screenWidth * 0.0f, MENU_SCREEN_MARGIN), 0.0f))
                    .x;
            // The DWARF gives atY 456.0f (as FlowScreen::Render's); the offsets from it are a guess
            float atY = 456.0f;
            CVector2D lr = DrawText("FEH_SEL", TA_Right, 0, CRGBA(255, 255, 255, 255), true,
                                    CVector2D(virtualX - 120.0f, atY - 25.0f), CVector2D(120.0f, 27.0f), false);
            CVector2D vecUVul(0.0f, 0.0f);
            CVector2D vecUVlr(1.0f, 1.0f);
            if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_ACCEPT, &vecUVul, &vecUVlr))
                DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, atY - 20.0f),
                           CVector2D(lr.x - 5.0f, atY), vecUVul, vecUVlr);
        }
    }
};

class OkScreen : public ConfirmationScreen
{
    void (*okFunc)(void *);
    void *okData;

public:
    static void OkFunc(SelectScreen *screen, int data)
    {
        OkScreen *oScreen = (OkScreen *)screen;
        void (*callFunc)(void *) = oScreen->okFunc;
        void *callData = oScreen->okData;
        PopScreen(false);
        callFunc(callData);
    }
    OkScreen(const char *title, const char *subtitle, void (*okFunc)(void *), void *okData)
        : ConfirmationScreen(title, subtitle, true)
    {
        this->okFunc = okFunc;
        this->okData = okData;
        AddItem(new ActionSelection("FEM_OK", OkFunc, 0));
    }
};

#if !defined(INDOROLEPLAY_STANDALONE)
class CloudWaitScreen : public ConfirmationScreen
{
    void (*okFunc)(void *);
    void *okData;
    double lastTime;

public:
    CloudWaitScreen(const char *title, const char *subtitle, void (*okFunc)(void *), void *okData)
        : ConfirmationScreen(title, subtitle, false)
    {
        this->okFunc = okFunc;
        this->okData = okData;
        lastTime = OS_TimeAccurate();
    }
    virtual void Render(int stackPos)
    {
        ConfirmationScreen::Render(stackPos);
        // the upload's result (1 succeeded, anything else but 0 failed), or a failure after 20 seconds without one
        long long cs_ret = GetCloudUploadResult();
        if (cs_ret != 0 || lastTime + 20.0 < OS_TimeAccurate())
        {
            PopScreen(false);
            if (cs_ret == 1)
                PushScreen(new OkScreen("FET_SG", "FES_SSC", SaveDone, NULL), false);
            else
                PushScreen(new OkScreen("FET_SG", "FES_SVF", SaveDone, NULL), false);
        }
    }
    static void SaveDone(void *data) { PopScreen(false); }
};
#endif

class GameScreen : public CharSelectScreen
{
public:
    GameScreen()
        : CharSelectScreen("FEH_LOA", true)
    {
        AddItem(new SettingSelection(MS_Traffic));
        AddItem(new SettingSelection(MS_Targeting));
        AddItem(new SettingSelection(MS_CamHeight));
        // Not in the arm64 build: its line table has no line 2219 (this AddItem) between 2214 and 2229, as it has no
        // Immersion TouchSense (OSWrapperInt.cpp)
#if !defined(__aarch64__)
        AddItem(new SettingSelection(MS_VibrationFeedback));
#endif
        AddItem(new SettingSelection(MS_FrameLimiter));
#if !defined(INDOROLEPLAY_STANDALONE)
        if (hasTouchScreen)
            AddItem(new ActionSelection("MOB_SCI", OnSocialClub, 0));
#endif
        AddItem(new ActionSelection("MOB_RTD", OnRestoreDefaults, 0));
        renderLastAtBottom = true;
    }
};

static void OnSelectKey(SelectScreen *screen, int32 data)
{
    bInputDialogActive = true;
}

struct MappingStruct
{
    char m_szTag[256];
    char m_szHelpTag[256];
    HIDMapping m_Mapping;
    bool m_bNegate;
    OSArray<int> m_Whitelist;

    MappingStruct() {}
    MappingStruct(const char *pszTag, const char *pszHelpTag, HIDMapping Mapping, bool bNegate)
    {
        strcpy(m_szTag, pszTag);
        strcpy(m_szHelpTag, pszHelpTag);

        m_Mapping = Mapping;
        m_bNegate = bNegate;
    }
};

class KeyboardControlsScreen : public SelectScreen
{
public:
    struct KeyboardMappingSelection : public SelectScreen::MenuSelection
    {
        void (*OnSelect)(SelectScreen *, int32);
        int data;

        KeyboardMappingSelection(const char *tag, void (*onSelect)(SelectScreen *, int32), int data)
            : MenuSelection(tag),
              OnSelect(onSelect),
              data(data)
        {
        }

        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (SelectPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                PlaySelectSound();
                OnSelect(fromScreen, data);
            }
        }

        virtual void Render(SelectScreen *fromScreen, CVector2D location, CVector2D bounds, float selectAlpha)
        {
            float midY = location.y + bounds.y * 0.5f - 8.0f - selectAlpha;

            CRGBA color(255, 255, 255, 255);

            if (bInputDialogActive == true)
                color = selectAlpha > 0.0f ? CRGBA(255, 255, 255, 255) : CRGBA(128, 128, 128, 128);

            bool bConflicted = ((KeyboardControlsScreen *)fromScreen)->IsConflictedControl(tag);
            if (bConflicted == true)
            {
                fromScreen->DrawText(GetTitle(), TA_Left, 2, color, true, CVector2D(35.0f, midY),
                                     CVector2D(300.0f, selectAlpha * 2.0f + 16.0f), false);
                fromScreen->DrawText(((KeyboardControlsScreen *)fromScreen)->GetMappingFromTag(tag), TA_Right, 2,
                                     CRGBA(255, 0, 0, 255), true, CVector2D(345.0f, midY),
                                     CVector2D(280.0f, selectAlpha * 2.0f + 16.0f), false);
                fromScreen->DrawText("MOB_X99", TA_Left, 2, CRGBA(255, 0, 0, 255), true, CVector2D(20.0f, midY),
                                     CVector2D(10.0f, selectAlpha * 2.0f + 16.0f), false);
            }
            else
            {
                fromScreen->DrawText(GetTitle(), TA_Left, 2, color, true, CVector2D(20.0f, midY),
                                     CVector2D(300.0f, selectAlpha * 2.0f + 16.0f), false);
                fromScreen->DrawText(((KeyboardControlsScreen *)fromScreen)->GetMappingFromTag(tag), TA_Right, 2, color,
                                     true, CVector2D(345.0f, midY), CVector2D(280.0f, selectAlpha * 2.0f + 16.0f),
                                     false);
            }
        }
    };

    OSArray<MappingStruct> m_MappingStructs;
    float m_fAnchorY;
    float m_fScrollY;
    CRect m_RectOnFoot;
    CRect m_RectInCar;
    CRect m_RectRestoreDefaults;
    bool m_bAutoScroll;
    int m_nAdjustmentMode;
    // the button a touch began on (0 on foot, 1 in car, 2 restore defaults, -1 none): it acts on a release over it
    int m_nInitialTouchID;
    float m_fHelpOpacityTop;
    float m_fHelpOpacityBottom;
    float m_fConflictedOpacity;
    bool m_bConflicts;
    char m_szHelpTop[256];
    char m_szHelpBottom[256];

    KeyboardControlsScreen()
        : SelectScreen("", true)
    {
        bInputDialogActive = false;
        m_fAnchorY = m_fScrollY = 0.0f;
        m_nInitialTouchID = -1;
        m_bAutoScroll = false;
        m_fHelpOpacityTop = m_fHelpOpacityBottom = m_fConflictedOpacity = 0.0f;
        m_bConflicts = false;
        m_szHelpTop[0] = '\0';
        m_szHelpBottom[0] = '\0';

        m_nAdjustmentMode = (FindPlayerPed(-1) && FindPlayerPed(-1)->GetPedState() == PED_DRIVING)
                                ? ADJUSTMENT_MODE_IN_CAR
                                : ADJUSTMENT_MODE_ON_FOOT;
        if (m_nAdjustmentMode == ADJUSTMENT_MODE_ON_FOOT)
        {
            DoOnFootMappings();
        }
        else
        {
            DoVehicleMappings();
        }
    }

    void DoOnFootMappings()
    {
        m_MappingStructs.Clear();
        RemoveAllItems();

        m_MappingStructs.Add(MappingStruct("MOB_KMP", "MOB_X57", HID_MAPPING_PED_MOVE_Y, true));
        m_MappingStructs.Add(MappingStruct("MOB_KML", "MOB_X55", HID_MAPPING_PED_MOVE_X, true));
        m_MappingStructs.Add(MappingStruct("MOB_KMB", "MOB_X58", HID_MAPPING_PED_MOVE_Y, false));
        m_MappingStructs.Add(MappingStruct("MOB_KMR", "MOB_X56", HID_MAPPING_PED_MOVE_X, false));
        m_MappingStructs.Add(MappingStruct("MOB_KAT", "MOB_X00", HID_MAPPING_ATTACK, false));
        m_MappingStructs.Add(MappingStruct("MOB_KEC", "MOB_X01", HID_MAPPING_ENTER_CAR, false));
        m_MappingStructs.Add(MappingStruct("MOB_KSP", "MOB_X02", HID_MAPPING_SPRINT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KJU", "MOB_X03", HID_MAPPING_JUMP, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPW", "MOB_X04", HID_MAPPING_PREV_WEAPON, false));
        m_MappingStructs.Add(MappingStruct("MOB_KNW", "MOB_X05", HID_MAPPING_NEXT_WEAPON, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCR", "MOB_X06", HID_MAPPING_CROUCH, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCC", "MOB_X07", HID_MAPPING_CAMERA_CLOSER, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCF", "MOB_X08", HID_MAPPING_CAMERA_FARTHER, false));
        m_MappingStructs.Add(MappingStruct("MOB_KST", "MOB_X09", HID_MAPPING_VITAL_STATS, false));
        m_MappingStructs.Add(MappingStruct("MOB_KLB", "MOB_X10", HID_MAPPING_PED_LOOK_BACK, false));
        m_MappingStructs.Add(MappingStruct("MOB_KTA", "MOB_X11", HID_MAPPING_ENTER_AND_EXIT_TARGETING, false));
        m_MappingStructs.Add(MappingStruct("MOB_KZI", "MOB_X12", HID_MAPPING_WEAPON_ZOOM_IN, false));
        m_MappingStructs.Add(MappingStruct("MOB_KZO", "MOB_X13", HID_MAPPING_WEAPON_ZOOM_OUT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPH", "MOB_X14", HID_MAPPING_PHONE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KMS", "MOB_X15", HID_MAPPING_MISSION_START_AND_CANCEL, false));
        m_MappingStructs.Add(MappingStruct("MOB_KGR", "MOB_X19", HID_MAPPING_GANG_RECRUIT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KGI", "MOB_X20", HID_MAPPING_GANG_IGNORE, false));
        WhitelistAdd(HID_MAPPING_CAMERA_CLOSER, HID_MAPPING_WEAPON_ZOOM_IN);
        WhitelistAdd(HID_MAPPING_CAMERA_FARTHER, HID_MAPPING_WEAPON_ZOOM_OUT);
        WhitelistAdd(HID_MAPPING_PHONE, HID_MAPPING_GANG_RECRUIT);
        WhitelistAdd(HID_MAPPING_MISSION_START_AND_CANCEL, HID_MAPPING_GANG_IGNORE);

        for (int ndx = 0; ndx < m_MappingStructs.n(); ndx++)
            AddItem(new KeyboardMappingSelection(m_MappingStructs[ndx].m_szTag, OnSelectKey, 0));
    }

    // two controls that may share a key without being flagged as a conflict
    void WhitelistAdd(HIDMapping Mapping0, HIDMapping Mapping1)
    {
        int nMappingIndex0 = -1;
        int nMappingIndex1 = -1;

        for (int ndx = 0; ndx < m_MappingStructs.n(); ndx++)
        {
            if (m_MappingStructs[ndx].m_Mapping == Mapping0)
                nMappingIndex0 = ndx;
            if (m_MappingStructs[ndx].m_Mapping == Mapping1)
                nMappingIndex1 = ndx;
        }

        if (nMappingIndex0 == -1 || nMappingIndex1 == -1)
            return;

        m_MappingStructs[nMappingIndex0].m_Whitelist.Add(nMappingIndex1);
        m_MappingStructs[nMappingIndex1].m_Whitelist.Add(nMappingIndex0);
    }

    void DoVehicleMappings()
    {
        m_MappingStructs.Clear();
        RemoveAllItems();

        m_MappingStructs.Add(MappingStruct("MOB_KAC", "MOB_X61", HID_MAPPING_ACCELERATE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KSL", "MOB_X59", HID_MAPPING_VEHICLE_STEER_X, true));
        m_MappingStructs.Add(MappingStruct("MOB_KBR", "MOB_X62", HID_MAPPING_BRAKE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KSR", "MOB_X60", HID_MAPPING_VEHICLE_STEER_X, false));
        m_MappingStructs.Add(MappingStruct("MOB_KEC", "MOB_X25", HID_MAPPING_ENTER_CAR, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCC", "MOB_X26", HID_MAPPING_CAMERA_CLOSER, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCF", "MOB_X27", HID_MAPPING_CAMERA_FARTHER, false));
        m_MappingStructs.Add(MappingStruct("MOB_KRP", "MOB_X28", HID_MAPPING_RADIO_PREV_STATION, false));
        m_MappingStructs.Add(MappingStruct("MOB_KRN", "MOB_X29", HID_MAPPING_RADIO_NEXT_STATION, false));
        m_MappingStructs.Add(MappingStruct("MOB_KST", "MOB_X30", HID_MAPPING_VITAL_STATS, false));
        m_MappingStructs.Add(MappingStruct("MOB_KHB", "MOB_X31", HID_MAPPING_HANDBRAKE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KHN", "MOB_X32", HID_MAPPING_HORN, false));
        m_MappingStructs.Add(MappingStruct("MOB_KLL", "MOB_X33", HID_MAPPING_VEHICLE_LOOK_LEFT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KLR", "MOB_X34", HID_MAPPING_VEHICLE_LOOK_RIGHT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KVB", "MOB_X35", HID_MAPPING_VEHICLE_LOOK_BACK, false));
        m_MappingStructs.Add(MappingStruct("MOB_KEQ", "MOB_X36", HID_MAPPING_AUTO_HYDRAULICS, false));
        m_MappingStructs.Add(
            MappingStruct("MOB_KVM", "MOB_X37", HID_MAPPING_MISSION_START_AND_CANCEL_VIGILANTE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KFA", "MOB_X38", HID_MAPPING_FLIGHT_ASCEND, false));
        m_MappingStructs.Add(MappingStruct("MOB_KFD", "MOB_X39", HID_MAPPING_FLIGHT_DESCEND, false));
        m_MappingStructs.Add(MappingStruct("MOB_KFP", "MOB_X40", HID_MAPPING_FLIGHT_PRIMARY_ATTACK, false));
        m_MappingStructs.Add(MappingStruct("MOB_KFS", "MOB_X41", HID_MAPPING_FLIGHT_SECONDARY_ATTACK, false));
        m_MappingStructs.Add(MappingStruct("MOB_KNI", "MOB_X44", HID_MAPPING_NITRO, false));
        m_MappingStructs.Add(MappingStruct("MOB_KLH", "MOB_X45", HID_MAPPING_LOCK_HYDRAULICS, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCU", "MOB_X47", HID_MAPPING_CRANE_UP, false));
        m_MappingStructs.Add(MappingStruct("MOB_KCD", "MOB_X48", HID_MAPPING_CRANE_DOWN, false));
        m_MappingStructs.Add(MappingStruct("MOB_KDC", "MOB_X49", HID_MAPPING_DROP_CRANE, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPL", "MOB_X63", HID_MAPPING_FLIGHT_ALT_LEFT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPR", "MOB_X64", HID_MAPPING_FLIGHT_ALT_RIGHT, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPU", "MOB_X65", HID_MAPPING_FLIGHT_ALT_UP, false));
        m_MappingStructs.Add(MappingStruct("MOB_KPD", "MOB_X66", HID_MAPPING_FLIGHT_ALT_DOWN, false));
        WhitelistAdd(HID_MAPPING_HANDBRAKE, HID_MAPPING_FLIGHT_DESCEND);
        WhitelistAdd(HID_MAPPING_VEHICLE_LOOK_LEFT, HID_MAPPING_FLIGHT_SECONDARY_ATTACK);
        WhitelistAdd(HID_MAPPING_VEHICLE_LOOK_RIGHT, HID_MAPPING_FLIGHT_PRIMARY_ATTACK);
        WhitelistAdd(HID_MAPPING_VEHICLE_LOOK_RIGHT, HID_MAPPING_DROP_CRANE);
        WhitelistAdd(HID_MAPPING_AUTO_HYDRAULICS, HID_MAPPING_CRANE_UP);
        WhitelistAdd(HID_MAPPING_FLIGHT_PRIMARY_ATTACK, HID_MAPPING_DROP_CRANE);

        for (int ndx = 0; ndx < m_MappingStructs.n(); ndx++)
            AddItem(new KeyboardMappingSelection(m_MappingStructs[ndx].m_szTag, OnSelectKey, 0));
    }

    GxtChar *GetMappingFromTag(const char *pszTag)
    {
        if (CHID::GetInstance() && CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
        {
            CHIDKeyboard *pKeyboard = (CHIDKeyboard *)CHID::GetInstance();
            for (int ndx = 0; ndx < m_MappingStructs.n(); ndx++)
            {
                if (strcasecmp(m_MappingStructs[ndx].m_szTag, pszTag) == 0)
                    return pKeyboard->GetMappingString(m_MappingStructs[ndx].m_Mapping,
                                                       m_MappingStructs[ndx].m_bNegate);
            }
        }
        return CHIDKeyboard::GetMappingString(KK_MAX);
    }

    bool IsConflictedControl(const char *pszTag)
    {
        for (int i = 0; i < items.n(); i++)
        {
            if (strcasecmp(items[i]->tag, pszTag) == 0)
            {
                for (int inner = 0; inner < items.n(); inner++)
                {
                    if (i != inner && GetMappingFromTag(pszTag) == GetMappingFromTag(m_MappingStructs[inner].m_szTag))
                    {
                        bool bInWhitelist = false;
                        for (int whitelist = 0; whitelist < m_MappingStructs[i].m_Whitelist.n(); whitelist++)
                        {
                            if (m_MappingStructs[i].m_Whitelist[whitelist] == inner)
                            {
                                bInWhitelist = true;
                                break;
                            }
                        }
                        if (!bInWhitelist)
                        {
                            m_bConflicts = true;
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    virtual float GetScrollY() { return m_fScrollY; }
    virtual bool LoopSelections() { return false; }
    void ManageScrolling(float fDeltaTime)
    {
        m_fScrollY += LIB_PointerGetWheel(0) * GetYSize(0) * 0.5f;

        if (DownPressed() || UpPressed())
            m_bAutoScroll = true;

        if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonPressed)
            m_bAutoScroll = false;

        CRect RectScissor = GetScissorRect();

        if (m_bAutoScroll && selectedItem != -1)
        {
            float yCoord = GetStartY() + GetScrollY() + GetYSize(0) * selectedItem;
            if (yCoord < RectScissor.bottom * (MENU_HEIGHT / OS_ScreenGetHeight()))
                m_fScrollY += GetYSize(0) * fDeltaTime * 7.5f;
            if (yCoord + GetYSize(0) > RectScissor.top * (MENU_HEIGHT / OS_ScreenGetHeight()))
                m_fScrollY -= GetYSize(0) * fDeltaTime * 7.5f;
        }

        static CVector2D lastMouseCoords = gMobileMenu.pointerCoords[lastDevice];

        if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonPressed &&
            gMobileMenu.pointerCoords[lastDevice].y > RectScissor.bottom * (MENU_HEIGHT / OS_ScreenGetHeight()) &&
            gMobileMenu.pointerCoords[lastDevice].y < RectScissor.top * (MENU_HEIGHT / OS_ScreenGetHeight()))
            m_fAnchorY = gMobileMenu.pointerCoords[lastDevice].y;
        else if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown && m_fAnchorY != 0.0f)
            m_fScrollY += gMobileMenu.pointerCoords[lastDevice].y - lastMouseCoords.y;
        else if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonUp)
            m_fAnchorY = 0.0f;

        m_fScrollY = CMaths::Max(CMaths::Min(m_fScrollY, 0.0f),
                                 -(m_MappingStructs.n() * GetYSize(0)) + (GetEndY() - GetStartY()));
        lastMouseCoords = gMobileMenu.pointerCoords[lastDevice];
    }
    virtual float GetYSize(int item) { return (GetEndY() - GetStartY()) / 10.5f; }
    virtual float GetStartY() { return 120.0f; }
    virtual float GetEndY() { return 410.0f; }
    virtual float GetMenuLeft() { return 20.0f; }

    virtual CRect GetScissorRect()
    {
        float fTop = GetStartY() / MENU_HEIGHT * OS_ScreenGetHeight();
        float fBottom = fTop + (GetEndY() - GetStartY()) / MENU_HEIGHT * OS_ScreenGetHeight();
        return CRect(0.0f, fTop, OS_ScreenGetWidth(), fBottom);
    }

    virtual bool IsScrolling()
    {
        return m_fAnchorY != 0.0f && fabsf(gMobileMenu.pointerCoords[lastDevice].y - m_fAnchorY) > GetYSize(0) * 0.5f;
    }

    virtual void OnBack()
    {
        if (bInputDialogActive)
        {
            bInputDialogActive = false;
            return;
        }
        SelectScreen::OnBack();
    }

    void RemapKey(OSKeyboardKey Key, MouseButtons MouseButton)
    {
        if (CHID::GetInstance() && CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
        {
            CHIDKeyboard *pHIDKeyboard = (CHIDKeyboard *)CHID::GetInstance();
            pHIDKeyboard->ReplaceMapping(m_MappingStructs[selectedItem].m_Mapping, Key,
                                         m_MappingStructs[selectedItem].m_bNegate, MouseButton);

            // a few controls share their key with others
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_PHONE)
            {
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_SWAP_WEAPONS_AND_PURCHASE, Key, false, MouseButton);
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_DROP_ITEM, Key, false, MouseButton);
            }
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_MISSION_START_AND_CANCEL_VIGILANTE)
            {
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_VEHICLE_BOMB, Key, false, MouseButton);
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_STINGER, Key, false, MouseButton);
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_GRAB, Key, false, MouseButton);
            }
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_CRANE_UP)
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_HELICOPTER_MAGNET_UP, Key, false, MouseButton);
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_CRANE_DOWN)
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_HELICOPTER_MAGNET_DOWN, Key, false, MouseButton);
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_DROP_CRANE)
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_MAGNET, Key, false, MouseButton);
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_GANG_RECRUIT)
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_GANG_FOLLOW, Key, false, MouseButton);
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_GANG_IGNORE)
                pHIDKeyboard->ReplaceMapping(HID_MAPPING_GANG_HOLD_POSITION, Key, false, MouseButton);
            if (m_MappingStructs[selectedItem].m_Mapping == HID_MAPPING_VEHICLE_STEER_X)
                pHIDKeyboard->ReplaceMapping(m_MappingStructs[selectedItem].m_bNegate ? HID_MAPPING_VEHICLE_STEER_LEFT
                                                                                      : HID_MAPPING_VEHICLE_STEER_RIGHT,
                                             Key, false, MouseButton);

            pHIDKeyboard->SaveMappingsToDisk();
        }

        bInputDialogActive = false;
        PlaySelectSound();
    }
    void RestoreDefaults()
    {
        CHIDKeyboard::RestoreDefaultMappings();
        if (CHID::GetInstance() && CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
        {
            CHIDKeyboard *pHIDKeyboard = (CHIDKeyboard *)CHID::GetInstance();
            pHIDKeyboard->SaveMappingsToDisk();
        }
    }

    virtual void Update(float deltaTime)
    {
        static float LastSelectedItem = -1.0f;

        if (selectedItem != LastSelectedItem)
        {
            strcpy(m_szHelpBottom, m_szHelpTop);
            m_fHelpOpacityBottom = m_fHelpOpacityTop;
            m_fHelpOpacityTop = 0.0f;
            LastSelectedItem = selectedItem;
        }

        if (selectedItem != -1)
        {
            strcpy(m_szHelpTop, m_MappingStructs[selectedItem].m_szHelpTag);
            m_fHelpOpacityTop = CMaths::Min(m_fHelpOpacityTop + deltaTime * 3.0f, 1.0f);
        }
        else
            m_fHelpOpacityTop = CMaths::Max(m_fHelpOpacityTop - deltaTime * 3.0f, 0.0f);

        if (m_bConflicts)
            m_fConflictedOpacity = CMaths::Min(m_fConflictedOpacity + deltaTime * 3.0f, 1.0f);
        else
            m_fConflictedOpacity = CMaths::Max(m_fConflictedOpacity - deltaTime * 3.0f, 0.0f);

        m_fHelpOpacityBottom = CMaths::Max(m_fHelpOpacityBottom - deltaTime * 3.0f, 0.0f);

        if (bInputDialogActive == true)
        {
            for (int ndx = 0; ndx < KK_MAX; ndx++)
            {
                if (LIB_KeyboardState((OSKeyboardKey)ndx) == OSPS_ButtonReleased && ndx != KK_ESCAPE)
                {
                    RemapKey((OSKeyboardKey)ndx, (MouseButtons)-1);  // -1: no mouse button
                    return;
                }

                // the three mouse buttons (checked again for every key: harmless)
                for (int ndx = 0; ndx < 3; ndx++)
                {
                    if (LIB_PointerGetButton(0, ndx) == OSPS_ButtonReleased)
                    {
                        RemapKey(KK_MAX, (MouseButtons)ndx);
                        return;
                    }
                }
            }

            float fWheelDelta = LIB_PointerGetWheel(0);
            if (fWheelDelta != 0.0f)
            {
                RemapKey(KK_MAX, fWheelDelta > 0.0f ? MOUSE_WHEEL_FORWARD : MOUSE_WHEEL_BACKWARD);
                return;
            }

            if (hasBack && BackPressed() == true)
            {
                OnBack();
                PlayBackSound();
                return;
            }

            MenuScreen::Update(deltaTime);
        }
        else
        {
            ManageScrolling(deltaTime);
            SelectScreen::Update(deltaTime);
        }

        int x = 0, y = 0;
        LIB_PointerGetCoordinates(lastDevice, &x, &y, NULL);
        CVector2D vecCoords(x, y);

        if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonPressed && !bInputDialogActive)
        {
            m_nInitialTouchID = -1;
            if (CWidget::IsInsideRect(vecCoords, m_RectRestoreDefaults))
                m_nInitialTouchID = 2;
            else if (CWidget::IsInsideRect(vecCoords, m_RectOnFoot) == true)
                m_nInitialTouchID = 0;
            else if (CWidget::IsInsideRect(vecCoords, m_RectInCar) == true)
                m_nInitialTouchID = 1;
        }

        if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
        {
            if (m_nInitialTouchID == 2 && CWidget::IsInsideRect(vecCoords, m_RectRestoreDefaults) == true)
            {
                RestoreDefaults();
                PlaySelectSound();
            }
            else if (m_nInitialTouchID == 0 && CWidget::IsInsideRect(vecCoords, m_RectOnFoot) == true &&
                     m_nAdjustmentMode != ADJUSTMENT_MODE_ON_FOOT)
            {
                PlayNavSound();
                DoOnFootMappings();
                m_nAdjustmentMode = ADJUSTMENT_MODE_ON_FOOT;
                m_fScrollY = 0.0f;
            }
            else if (m_nInitialTouchID == 1 && CWidget::IsInsideRect(vecCoords, m_RectInCar) == true &&
                     m_nAdjustmentMode != ADJUSTMENT_MODE_IN_CAR)
            {
                PlayNavSound();
                DoVehicleMappings();
                m_nAdjustmentMode = ADJUSTMENT_MODE_IN_CAR;
                m_fScrollY = 0.0f;
            }
        }
    }

    virtual void Render(int stackPos)
    {
        m_bConflicts = false;
        SelectScreen::Render(stackPos);

        DrawText(m_szHelpBottom, TA_Left, 2, CRGBA(240, 240, 240, opacity * 255.0f * m_fHelpOpacityBottom), true,
                 CVector2D(30.0f, 460.0f), CVector2D(490.0f, 12.0f), false);
        DrawText(m_szHelpTop, TA_Left, 2, CRGBA(240, 240, 240, opacity * 255.0f * m_fHelpOpacityTop), true,
                 CVector2D(30.0f, 460.0f), CVector2D(490.0f, 12.0f), false);
        DrawText("MOB_X98", TA_Left, 2, CRGBA(255, 0, 0, opacity * 255.0f * m_fConflictedOpacity), true,
                 CVector2D(30.0f, 445.0f), CVector2D(490.0f, 12.0f), false);

        if (bInputDialogActive == true)
        {
            CRGBA quadColors[4] = {
                CRGBA(0, 0, 0, 128),
                CRGBA(0, 0, 0, 128),
                CRGBA(128, 128, 128, 192),
                CRGBA(128, 128, 128, 192),
            };
            DrawQuad(CVector2D(200.0f, 174.0f), CVector2D(440.0f, 274.0f), quadColors);

            DrawText(TheText.Get("MOB_DLG"), TA_Left, 1, CRGBA(240, 240, 240, 255), true, CVector2D(210.0f, 180.0f),
                     CVector2D(220.0f, 18.0f), true);
            DrawText(TheText.Get("MOB_ESC"), TA_Left, 1, CRGBA(240, 240, 240, 255), true, CVector2D(210.0f, 240.0f),
                     CVector2D(220.0f, 18.0f), true);
        }

        float fScaleX = SCREEN_WIDTH / DEFAULT_HUD_WIDTH * 70.0f;
        float fScaleY = SCREEN_WIDTH / DEFAULT_HUD_WIDTH * 18.0f;

        m_RectOnFoot = CRect(SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH - fScaleX * 3.1f,
                             SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 70.0f - fScaleY,
                             SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH - fScaleX * 0.1f,
                             SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 70.0f + fScaleY);
        m_RectInCar = CRect(SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH + fScaleX * 0.1f,
                            SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 70.0f - fScaleY,
                            SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH + fScaleX * 3.1f,
                            SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 70.0f + fScaleY);
        m_RectRestoreDefaults = CRect(SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH - fScaleX * 1.5f,
                                      SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 30.0f - fScaleY,
                                      SCREEN_WIDTH / DEFAULT_HUD_WIDTH * MENU_HALF_WIDTH + fScaleX * 1.5f,
                                      SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT * 30.0f + fScaleY);

        if (m_nAdjustmentMode == ADJUSTMENT_MODE_ON_FOOT)
            CSprite2d::DrawRect(m_RectOnFoot, CRGBA(240, 240, 240, opacity * 102.0f),
                                CRGBA(153, 204, 153, opacity * 102.0f), CRGBA(153, 204, 153, opacity * 50.8f),
                                CRGBA(153, 204, 153, opacity * 50.8f));
        else
            CSprite2d::DrawRect(m_RectInCar, CRGBA(240, 240, 240, opacity * 102.0f),
                                CRGBA(153, 204, 153, opacity * 102.0f), CRGBA(153, 204, 153, opacity * 50.8f),
                                CRGBA(153, 204, 153, opacity * 50.8f));

        float fCenterSize = m_RectOnFoot.Width() * 0.95f;

        CFont::SetBackground(false, false);
        CFont::SetOrientation(FO_CENTRE);
        CFont::SetCentreSize(fCenterSize);
        CFont::SetProportional(true);
        CFont::SetEdge(1);
        CFont::SetFontStyle(FO_FONT_STYLE_SPACEAGE);
        CFont::SetWrapx(SCREEN_WIDTH);
        CFont::SetColor(CRGBA(255, 255, 255, opacity * 255.0f));
        CFont::SetDropColor(CRGBA(0, 0, 0, opacity * 255.0f));

        float fTextScale = m_RectOnFoot.Height() * 0.03f;
        CFont::SetScale(fTextScale);

        if (GxtChar *pString = TheText.Get("HUD_FOT"))
        {
            float fLength = CFont::GetStringWidth(pString, true, false);
            if (fLength > fCenterSize)
            {
                fTextScale *= fCenterSize / fLength;
                CFont::SetScale(fTextScale);
            }
        }
        if (GxtChar *pString = TheText.Get("HUD_VEH"))
        {
            float fLength = CFont::GetStringWidth(pString, true, false);
            if (fLength > fCenterSize)
            {
                fTextScale *= fCenterSize / fLength;
                CFont::SetScale(fTextScale);
            }
        }
        if (GxtChar *pString = TheText.Get("HUD_DEF"))
        {
            float fLength = CFont::GetStringWidth(pString, true, false);
            if (fLength > fCenterSize)
            {
                fTextScale *= fCenterSize / fLength;
                CFont::SetScale(fTextScale);
            }
        }

        CFont::PrintString(m_RectOnFoot.GetCenter().x, m_RectOnFoot.GetCenter().y - CFont::GetHeight(false) * 0.5f,
                           TheText.Get("HUD_FOT"));
        CFont::RenderFontBuffer();
        CFont::PrintString(m_RectInCar.GetCenter().x, m_RectInCar.GetCenter().y - CFont::GetHeight(false) * 0.5f,
                           TheText.Get("HUD_VEH"));
        CFont::RenderFontBuffer();
        CFont::PrintString(m_RectRestoreDefaults.GetCenter().x,
                           m_RectRestoreDefaults.GetCenter().y - CFont::GetHeight(false) * 0.5f,
                           TheText.Get("HUD_DEF"));
        CFont::RenderFontBuffer();
    }
};

class ControlsScreen : public CharSelectScreen
{
public:
    static void DoAdjustableHUD(SelectScreen *scr, int32 i) { CAdjustableHUD::Toggle(); }

    static void OnKeyboardControls(SelectScreen *scr, int32 i) { PushScreen(new KeyboardControlsScreen, false); }

    ControlsScreen()
        : CharSelectScreen("FEC_RED", true)
    {
        if (CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
            AddItem(new ActionSelection("FEC_KEY", OnKeyboardControls, 0));
        else
            AddItem(new ActionSelection("FEC_ADJ", DoAdjustableHUD, 0));
        AddItem(new SettingSelection(MS_TouchLayout));
        AddItem(new SettingSelection(MS_SteerType));
        AddItem(new SettingSelection(MS_Accelerometer));
        AddItem(new SettingSelection(MS_InvertLook));
        if (CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD)
        {
            AddItem(new SettingSelection(MS_JoypadLookX));
            AddItem(new SettingSelection(MS_JoypadLookY));
        }
        else if (CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
        {
            AddItem(new SettingSelection(MS_MouseSensitivityX));
            AddItem(new SettingSelection(MS_MouseSensitivityY));
        }
        else if (CHID::GetInputType() == HID_INPUT_TYPE_TOUCH)
        {
            AddItem(new SettingSelection(MS_BikeControl));
            AddItem(new SettingSelection(MS_SteerAnalogScale));
        }
        AddItem(new SettingSelection(MS_AutoClimb));
        AddItem(new ActionSelection("MOB_RTD", OnRestoreDefaults, 0));
        renderLastAtBottom = true;
    }
};

class DisplayScreen : public CharSelectScreen
{
public:
    DisplayScreen()
        : CharSelectScreen("FEH_DIS", true)
    {
        AddItem(new SettingSelection(MS_Brightness));
        AddItem(new SettingSelection(MS_Visuals));
        AddItem(new SettingSelection(MS_Resolution));
        AddItem(new SettingSelection(MS_DrawDistance));
        AddItem(new SettingSelection(MS_Shadows));
        AddItem(new SettingSelection(MS_CarReflections));
        AddItem(new SettingSelection(MS_Subtitles));
        AddItem(new ActionSelection("MOB_RTD", OnRestoreDefaults, 0));
        renderLastAtBottom = true;
    }
};

class AudioScreen : public CharSelectScreen
{
public:
    virtual void Update(float deltaTime) { CharSelectScreen::Update(deltaTime); }

    AudioScreen()
        : CharSelectScreen("FEH_AUD", true)
    {
        AddItem(new SettingSelection(MS_SFXVolume));
        AddItem(new SettingSelection(MS_MusicVolume));
        AddItem(new SettingSelection(MS_HRTF));
        AddItem(new SettingSelection(MS_Autotune));
        AddItem(new SettingSelection(MS_DefaultStation));
        AddItem(new RadioSelection);
        AddItem(new ActionSelection("MOB_RTD", OnRestoreDefaults, 0));
        renderLastAtBottom = true;
        if (MobileSettings::Get(MS_DefaultStation) <= RS_MP3)
        {
            AudioEngine.StartRadio(MobileSettings::Get(MS_DefaultStation), 0);
            AudioEngine.Service();
            AudioEngine.StopRadio(NULL, false);
            AudioEngine.Service();
            AudioEngine.RetuneRadio(MobileSettings::Get(MS_DefaultStation));
        }
    }

    virtual void OnBack()
    {
        MenuScreen::OnBack();
        AudioEngine.StopRadio(NULL, false);
        AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_RADIO_RETUNE_STOP, 0.0f, 1.0f);
        Menu_ApplyAudioSettings();
    }

    virtual void Render(int stackPos) { CharSelectScreen::Render(stackPos); }

    static void OnRestoreDefaults(SelectScreen *screen, int32 data)
    {
        SelectScreen::OnRestoreDefaults(screen, data);
        Menu_ApplyAudioSettings();
        AudioEngine.RetuneRadio(MobileSettings::Get(MS_DefaultStation));
    }

    struct RadioSelection : public SelectScreen::SettingSelection
    {
        RwTexture *radioTex[12];
        CVector2D ul;
        CVector2D lr;

        RadioSelection()
            : SettingSelection(MS_DefaultStation)
        {
            TextureDatabaseRuntime::Register(TextureDatabaseRuntime::GetDatabase("txd"));
            radioTex[0] = GetTexture("radio_playback");
            radioTex[1] = GetTexture("radio_krose");
            radioTex[2] = GetTexture("radio_KDST");
            radioTex[3] = GetTexture("radio_bounce");
            radioTex[4] = GetTexture("radio_SFUR");
            radioTex[5] = GetTexture("radio_RLS");
            radioTex[6] = GetTexture("radio_RADIOX");
            radioTex[7] = GetTexture("radio_csr");
            radioTex[8] = GetTexture("radio_kjah");
            radioTex[9] = GetTexture("radio_mastersounds");
            radioTex[10] = GetTexture("radio_WCTR");
            radioTex[11] = NULL;
        }

        virtual ~RadioSelection()
        {
            for (unsigned int i = 0; i < 12; i++)
                DestroyTexture(radioTex[i]);
        }

        virtual void Render(SelectScreen *fromScreen, CVector2D location, CVector2D bounds, float selectAlpha)
        {
            float radioWidth = MIN(bounds.y + 2.0f, (bounds.x + 2.0f) / 12.0f);
            float radioX = location.x + bounds.x * 0.5f - radioWidth * 6.0f;
            float radioY = location.y + bounds.y * 0.5f - radioWidth * 0.5f;

            ul.Set(radioX, radioY);
            lr.Set(radioX + radioWidth * 12.0f, radioY + radioWidth);

            CRGBA quadColors[4] = {CRGBA(0, 0, 0, 0), CRGBA(0, 0, 0, 0), CRGBA(240, 240, 240, 96),
                                   CRGBA(240, 240, 240, 96)};

            CRGBA quadColors2[4] = {CRGBA(255, 255, 255, 128), CRGBA(255, 255, 255, 128), CRGBA(255, 255, 255, 128),
                                    CRGBA(255, 255, 255, 128)};

            for (int i = 0; i < 11; i++)
            {
                const bool isSelected = MobileSettings::Get(forSetting) - 1 == i;

                fromScreen->DrawSprite(radioTex[i], CRGBA(255, 255, 255, isSelected ? 255 : 140),
                                       CVector2D(radioX, radioY), CVector2D(radioX + radioWidth, radioY + radioWidth),
                                       false);

                if (isSelected)
                {
                    fromScreen->DrawQuad(CVector2D(radioX, radioY), CVector2D(radioX + radioWidth, radioY + radioWidth),
                                         quadColors);

                    fromScreen->DrawQuad(CVector2D(radioX + 1.0f, radioY),
                                         CVector2D(radioX + radioWidth - 1.0f, radioY + 0.75f), quadColors2);
                    fromScreen->DrawQuad(CVector2D(radioX + 1.0f, radioY + radioWidth - 0.75f),
                                         CVector2D(radioX + radioWidth - 1.0f, radioY + radioWidth), quadColors2);
                    fromScreen->DrawQuad(CVector2D(radioX, radioY), CVector2D(radioX + 1.0f, radioY + radioWidth),
                                         quadColors2);
                    fromScreen->DrawQuad(CVector2D(radioX + radioWidth - 1.0f, radioY),
                                         CVector2D(radioX + radioWidth, radioY + radioWidth), quadColors2);
                }

                radioX += radioWidth;
            }
        }

        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (gMobileMenu.pointerState[lastDevice] != OSPS_ButtonReleased)
            {
                SettingSelection::HandleInput(fromScreen, deltaTime);
                return;
            }
            if (VectorInBox(gMobileMenu.pointerCoords[lastDevice], ul, lr))
            {
                int selected = (int)((gMobileMenu.pointerCoords[lastDevice].x - ul.x) * 12.0f / (lr.x - ul.x)) + 1;
                if (selected != RS_MP3 && selected != MobileSettings::Get(MS_DefaultStation))
                {
                    MobileSettings::Set(MS_DefaultStation, selected);
                    AudioEngine.RetuneRadio(selected);
                }
            }
        }
    };
};

// The original's constructor has a code-less if/else around everything after English (lines 3299-3301 leave no code,
// and French..Russian are a tab deeper than English) whose dead arm references Japenese first (the original emits it
// right after English). The condition's name is a placeholder, undecidable from the binary (#807): it must survive
// the front end (a literal or const false is folded there and emits nothing) and leave nothing in the DWARF (a
// file-scope flag would keep a variable entry, a local a const_value, a new member a declaration). Any inline free
// function that folds to false satisfies that and leaves no DIE at all, and the original's CU has no language or
// region getter (no CLocalisation anywhere in the binary), so nothing names the real one.
inline bool IsJapaneseBuild()
{
    return false;
}

class LanguageScreen : public CharSelectScreen
{
public:
    static void English(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 0);
        SCSetCurrentLangauge("en");
        Menu_ApplyLanguage();
    }

    static void French(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 1);
        SCSetCurrentLangauge("fr");
        Menu_ApplyLanguage();
    }

    static void Italian(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 3);
        SCSetCurrentLangauge("it");
        Menu_ApplyLanguage();
    }

    static void German(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 2);
        SCSetCurrentLangauge("de");
        Menu_ApplyLanguage();
    }

    static void Spanish(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 4);
        SCSetCurrentLangauge("es");
        Menu_ApplyLanguage();
    }

    static void Japenese(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 6);
        SCSetCurrentLangauge("ja");
        Menu_ApplyLanguage();
    }

    static void Russian(SelectScreen *fromScreen, int32 data)
    {
        MobileSettings::Set(MS_Language, 5);
        SCSetCurrentLangauge("ru");
        Menu_ApplyLanguage();
    }

    LanguageScreen()
        : CharSelectScreen("FEH_LAN", true)
    {
        AddItem(new ActionSelection("FEL_ENG", English, 0));
        if (IsJapaneseBuild())
            AddItem(new ActionSelection("FEL_JPN", Japenese, 0));
        else
        {
            if (!ForceGermanBuild)
            {
                AddItem(new ActionSelection("FEL_FRE", French, 0));
                AddItem(new ActionSelection("FEL_ITA", Italian, 0));
            }
            AddItem(new ActionSelection("FEL_GER", German, 0));
            if (!ForceGermanBuild)
            {
                AddItem(new ActionSelection("FEL_SPA", Spanish, 0));
                AddItem(new ActionSelection("FEL_JPN", Japenese, 0));
                AddItem(new ActionSelection("FEL_RUS", Russian, 0));
            }
        }
    }
};

bool IsCloudSlot(int slotNum)
{
    return UseCloudSaves && (slotNum == 6 || slotNum == 7);
}

class SaveSelectScreen : public CharSelectScreen
{
public:
    SaveSelectScreen(const char *title)
        : CharSelectScreen(title, true)
    {
        Menu_PopulateSaves(false);
    }

    virtual void Render(int stackPos) { CharSelectScreen::Render(stackPos); }

    virtual bool IsSaveLoadDeleteScreen() { return true; }

    struct SaveSelection : public SelectScreen::MenuSelection
    {
        int slotNum;
        bool autosave;

        SaveSelection(bool isAuto, int slot)
            : MenuSelection("")
        {
            slotNum = slot;
            autosave = isAuto;
        }

        virtual CRGBA GetColor()
        {
            if (autosave || IsCloudSlot(slotNum))
                return CRGBA(255, 255, 128, 255);
            return CRGBA(255, 255, 255, 255);
        }

        virtual GxtChar *GetTitle()
        {
            if (autosave)
            {
                GxtChar *aSaveTxt = TheText.Get("MOB_ASV");
                static GxtChar chars[256];
                GxtChar space[2] = {' ', 0};
                GxtCharStrcpy(chars, aSaveTxt);
                GxtCharStrcat(chars, space);
                GxtCharStrcat(chars, GetSaveName());
                return chars;
            }
            return GetSaveName();
        }

        GxtChar *GetSaveName()
        {
            if (CGenericGameStorage::GetSlot(slotNum) == SLOT_FILLED)
                return CGenericGameStorage::GetSlotFileNamePC(slotNum);
            if (IsCloudSlot(slotNum))
            {
                if (IsSCCloudAvailable())
                    sprintf(gString, "FEM_CS%d", slotNum + 1);
                else
                    strcpy(gString, "FEM_NC");
            }
            else
                sprintf(gString, "FEM_SL%d", slotNum + 1);
            return TheText.Get(gString);
        }
    };
};

class SaveScreen : public SaveSelectScreen
{
public:
    struct SaveScreenSelection : public SaveSelectScreen::SaveSelection
    {
        SaveScreen &ownerScreen;

        SaveScreenSelection(SaveScreen &owner, bool isAuto, int slot)
            : SaveSelection(isAuto, slot),
              ownerScreen(owner)
        {
        }

        static void SaveDone(void *data) { PopScreen(false); }

        static void SaveFailed(void *data) {}

        static void ConfirmSave(void *data)
        {
            SaveScreenSelection *obj = (SaveScreenSelection *)data;
            obj->Save();
        }

        void Save()
        {
            SaveGameStateType = eNormalSave;
            int ret = PcSaveHelper.SaveSlot(slotNum, false);
#if !defined(INDOROLEPLAY_STANDALONE)
            if (IsCloudSlot(slotNum))
                PushScreen(new CloudWaitScreen("FET_SG", "FESZ_WR", SaveDone, &slotNum), false);
            else if (ret != NO_ERR_SUCCESS)
#else
            if (ret != NO_ERR_SUCCESS)
#endif
                PushScreen(new OkScreen("FET_SG", "FES_SVF", SaveFailed, NULL), false);
            else
                PushScreen(new OkScreen("FET_SG", "FES_SSC", SaveDone, NULL), false);
        }

        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (SelectPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                if (!IsCloudSlot(slotNum) || IsSCCloudAvailable())
                {
                    PlaySelectSound();
                    if (CGenericGameStorage::GetSlot(slotNum) == SLOT_FILLED)
                        PushScreen(new YesNoScreen("FET_SG", "FESZ_QO", ConfirmSave, this, NULL), false);
                    else
                        Save();
                }
            }
        }
    };

    SaveScreen::SaveScreenSelection *deferredSelection;

    SaveScreen()
        : SaveSelectScreen("FET_SG")
    {
        deferredSelection = NULL;
        for (int i = 0; i < 8 - GameToSKip; i++)
            AddItem(new SaveScreenSelection(*this, false, i));
    }
};

class LoadScreen : public SaveSelectScreen
{
public:
    LoadScreen(bool shouldConfirm)
        : SaveSelectScreen("FET_LG")
    {
        AddItem(new LoadScreenSelection(true, shouldConfirm, 8));
        for (int i = 0; i < 8 - GameToSKip; i++)
            AddItem(new LoadScreenSelection(false, shouldConfirm, i));
    }

    struct LoadScreenSelection : public SaveSelectScreen::SaveSelection
    {
        bool shouldConfirm;

        LoadScreenSelection(bool isAuto, bool confirm, int slot)
            : SaveSelection(isAuto, slot)
        {
            shouldConfirm = confirm;
        }

        static void LoadDone(void *);

        static void LoadFailed(void *data) {}

        static void ConfirmLoad(void *data)
        {
            LoadScreenSelection *obj = (LoadScreenSelection *)data;
            obj->Load();
        }

        void Load()
        {
            if (Menu_LoadSlot(slotNum))
            {
                if (Menu_IsPlayingGame(true))
                    Menu_DrawLoadScreen(false, 30);
                gMobileMenu.Exit();
                gMobileMenu.CurrentGameNotResumable = false;
            }
            else
                PushScreen(new OkScreen("FET_LG", "FES_LCE", LoadFailed, NULL), false);
        }

        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (SelectPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                if (CGenericGameStorage::GetSlot(slotNum) == SLOT_FILLED)
                {
                    PlaySelectSound();
                    if (shouldConfirm)
                        PushScreen(new YesNoScreen("FET_LG", "FESZ_QL", ConfirmLoad, this, NULL), false);
                    else
                        Load();
                }
            }
        }
    };
};

class DeleteScreen : public SaveSelectScreen
{
public:
    DeleteScreen()
        : SaveSelectScreen("FES_DEL")
    {
        for (int i = 0; i < 8 - GameToSKip; i++)
        {
            if (!IsCloudSlot(i))
                AddItem(new DeleteScreenSelection(i));
        }
    }

    struct DeleteScreenSelection : public SaveSelectScreen::SaveSelection
    {
        DeleteScreenSelection(int slot)
            : SaveSelection(false, slot)
        {
        }

        static void ConfirmDelete(void *data)
        {
            DeleteScreenSelection *obj = (DeleteScreenSelection *)data;
            obj->Delete();
        }

        void Delete()
        {
            if (Menu_DeleteSlot(slotNum))
                Menu_PopulateSaves(true);
        }

        virtual void HandleInput(SelectScreen *fromScreen, float deltaTime)
        {
            if (SelectPressed() || gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                if (CGenericGameStorage::GetSlot(slotNum) == SLOT_FILLED)
                {
                    PlaySelectSound();
                    PushScreen(new YesNoScreen("FES_DEL", "FESZ_QD", ConfirmDelete, this, NULL), false);
                }
            }
        }
    };
};

class DownloadScreen : public CharSelectScreen
{
    int curPercent;
    int askedForRetry;

public:
    DownloadScreen()
        : CharSelectScreen("MOB_DNL", true)
    {
        askedForRetry = 0;
        SetupDataDownload();
        curPercent = 0;
    }

    void SetPercentage(int with) { curPercent = with; }

    static void RetryDownload(void *data)
    {
        ((DownloadScreen *)data)->askedForRetry = 0;
        CurrentDownloadingError = 0;
        startDownloadTime = OS_TimeMS();
    }

    static void CancelDownload(void *data) { RsGlobal.quit = true; }

    virtual void Render(int stackPos)
    {
        IsDownloadBack = true;
        CharSelectScreen::Render(stackPos);
        IsDownloadBack = false;
        DrawText("FES_WP8", TA_Left, 1, CRGBA(240, 240, 240, 255), true, CVector2D(GetMenuLeft(), 80.0f),
                 CVector2D(GetMenuRight() - GetMenuLeft(), 23.0f), true);
        DrawSlider(CVector2D(GetMenuLeft(), 300.0f), CVector2D(GetMenuRight(), 330.0f), curPercent * 0.01f, false, 255,
                   false);
        if (CurrentDownloadingError != 0 && !askedForRetry)
        {
            askedForRetry = 1;
            if (CurrentDownloadingError == 4)
                PushScreen(new YesNoScreen("FES_DLE", "FES_R81", RetryDownload, this, CancelDownload, false), false);
            else
                PushScreen(new YesNoScreen("FES_DLE", "FES_RTY", RetryDownload, this, CancelDownload, false), false);
        }
    }

    virtual void OnBack() { RsGlobal.quit = true; }
};

class BriefScreen : public CharSelectScreen
{
    float fBriefDisplay;
    int numBriefs;
    CVector2D lastCoords;

public:
    BriefScreen()
        : CharSelectScreen("FEH_BRI", true)
    {
        numBriefs = 20;
        for (int i = 0; i < 20; i++)
        {
            if (CMessages::PreviousBriefs[i].pMessage == NULL)
            {
                numBriefs = i;
                break;
            }
        }
        fBriefDisplay = 200.0f - ComputeTotalHeight();
    }

    virtual void Update(float deltaTime)
    {
        if (DownHeld() || ScrollDownHeld())
            fBriefDisplay -= deltaTime * 1.5f * 70.0f;
        else if (UpHeld() || ScrollUpHeld())
            fBriefDisplay += deltaTime * 1.5f * 70.0f;
        else if (gMobileMenu.pointerMode && gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown &&
                 gMobileMenu.pointerCoords[lastDevice].x > 200.0f)
            fBriefDisplay += gMobileMenu.pointerCoords[lastDevice].y - lastCoords.y;
        else
            fBriefDisplay += deltaTime * 0.15f * 70.0f;

        fBriefDisplay = CMaths::Max(CMaths::Min(fBriefDisplay, 100.0f), 150.0f - ComputeTotalHeight());

        lastCoords = gMobileMenu.pointerCoords[lastDevice];
        CharSelectScreen::Update(deltaTime);
    }

    virtual void Render(int stackPos)
    {
        Int32 i;
        float ScreenY = fBriefDisplay;
        for (i = numBriefs - 1; i >= 0; i--)
        {
            if (CMessages::PreviousBriefs[i].pMessage != NULL)
            {
                GxtChar *BriefStr = CMessages::PreviousBriefs[i].pMessage;
                CMessages::InsertNumberInString(
                    BriefStr, CMessages::PreviousBriefs[i].NumberToInsert, CMessages::PreviousBriefs[i].NumberToInsert2,
                    CMessages::PreviousBriefs[i].NumberToInsert3, CMessages::PreviousBriefs[i].NumberToInsert4,
                    CMessages::PreviousBriefs[i].NumberToInsert5, CMessages::PreviousBriefs[i].NumberToInsert6,
                    gGxtString);
                CMessages::InsertStringInString(gGxtString, CMessages::PreviousBriefs[i].pShortMessage);
                // fade out towards the top and the bottom of the list
                float alpha = 1.0f;
                if (ScreenY < 100.0f)
                    alpha = ScreenY / 50.0f - 1.0f;
                if (ScreenY > 410.0f)
                    alpha = (410.0f - ScreenY) / 20.0f + 1.0f;
                alpha = CMaths::Max(alpha, 0.0f);
                int nLines = 0;
                DrawTextDirect(gGxtString, TA_Left, 1, CRGBA(255, 255, 255, alpha * 255.0f), true,
                               CVector2D(GetMenuLeft(), ScreenY), CVector2D(630.0f - GetMenuLeft(), 20.0f), true,
                               &nLines);
                ScreenY += (nLines + 1.5f) * CFont::GetHeight(false) / (SCREEN_HEIGHT / DEFAULT_HUD_HEIGHT);
            }
        }
        CharSelectScreen::Render(stackPos);
    }

    float ComputeTotalHeight()
    {
        float fHeight = 0.0f;
        for (Int32 i = numBriefs - 1; i >= 0; i--)
        {
            GxtChar *BriefStr = CMessages::PreviousBriefs[i].pMessage;
            if (BriefStr == NULL)
                continue;
            CMessages::InsertNumberInString(
                BriefStr, CMessages::PreviousBriefs[i].NumberToInsert, CMessages::PreviousBriefs[i].NumberToInsert2,
                CMessages::PreviousBriefs[i].NumberToInsert3, CMessages::PreviousBriefs[i].NumberToInsert4,
                CMessages::PreviousBriefs[i].NumberToInsert5, CMessages::PreviousBriefs[i].NumberToInsert6, gGxtString);
            CMessages::InsertStringInString(gGxtString, CMessages::PreviousBriefs[i].pShortMessage);
            int nLines = 0;
            DrawTextDirect(gGxtString, TA_Left, 1, CRGBA(255, 255, 255, 0), true, CVector2D(GetMenuLeft(), fHeight),
                           CVector2D(630.0f - GetMenuLeft(), 20.0f), true, &nLines);
            fHeight += (nLines + 1.5f) * CFont::GetHeight(false) / HUD_MULT_Y;
        }
        return fHeight;
    }

    virtual void DrawBack(bool showAcceptButton) { MenuScreen::DrawBack(false); }
};

class StatsScreen : public SelectScreen
{
    float scrollPos;
    int currentCategory;
    CVector2D lastCoords;

public:
    static void StatsCat(SelectScreen *screen, int data)
    {
        StatsScreen *stats = (StatsScreen *)screen;
        if (stats->currentCategory == data)
            return;
        stats->scrollPos = -200.0f;
        stats->currentCategory = data;
        AddMenuStat((MenuStat)(data + eStatPlayer), 1);
    }

    StatsScreen()
        : SelectScreen("FEH_STA", true)
    {
        scrollPos = -200.0f;
        currentCategory = 0;
        AddMenuStat(eStats, 1);
        AddMenuStat((MenuStat)(currentCategory + eStatPlayer), 1);
        // the data is the category CStats::ConstructStatLine lists
        AddItem(new ActionSelection("FES_PLA", StatsCat, 0));
        AddItem(new ActionSelection("FES_MON", StatsCat, 1));
        AddItem(new ActionSelection("FES_WEA", StatsCat, 2));
        AddItem(new ActionSelection("FES_CRI", StatsCat, 3));
        AddItem(new ActionSelection("FES_GAN", StatsCat, 4));
        AddItem(new ActionSelection("FES_ACH", StatsCat, 5));
        AddItem(new ActionSelection("FES_MIS", StatsCat, 6));
        AddItem(new ActionSelection("FES_MSC", StatsCat, 7));
    }
    virtual void Update(float deltaTime)
    {
        SelectScreen::Update(deltaTime);
        if (ScrollDownHeld())
            scrollPos += deltaTime * 150.0f;
        else if (ScrollUpHeld())
            scrollPos += deltaTime * -150.0f;
        else if (gMobileMenu.pointerMode && gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown &&
                 gMobileMenu.pointerCoords[lastDevice].x > 200.0f)
        {
            scrollPos = MAX(scrollPos, -30.0f);
            scrollPos -= gMobileMenu.pointerCoords[lastDevice].y - lastCoords.y;
        }
        else
            scrollPos += deltaTime * 20.0f;
        if (scrollPos < -200.0f)
            scrollPos = -200.0f;
        lastCoords = gMobileMenu.pointerCoords[lastDevice];
    }

    virtual float GetMenuRight() { return 200.0f; }

    virtual void Render(int stackPos)
    {
        Int32 LinesWithStuff = CStats::ConstructStatLine(99999, currentCategory);
        CRGBA textColor(240, 240, 240, 255);
        CRGBA statTextColor(255, 255, 255, 255);
        int nSkipped = 0;
        float fLoopY = 50.0f - MAX(scrollPos, -30.0f) - 34.0f;
        bool skipNextLine = false;
        for (int32 Line = 0; Line < LinesWithStuff; Line++)
        {
            float ColourMult = 0.0f;
            CStats::ConstructStatLine(Line, currentCategory);
            if (gGxtString[0] != 0)
                fLoopY += 34.0f;
            float OnScreenY = fLoopY;
            while (OnScreenY < 50.0f)
                OnScreenY += (LinesWithStuff + 7) * 34.0f;
            while (OnScreenY > RsGlobal.screenHeight - 50.0f)
                OnScreenY -= (LinesWithStuff + 7) * 34.0f;
            if (OnScreenY > 20.0f && OnScreenY < 450.0f)
            {
                if (OnScreenY < 420.0f && OnScreenY > 390.0f)
                    ColourMult = (420.0f - OnScreenY) * 8.0f;
                if (OnScreenY > 50.0f && OnScreenY < 80.0f)
                    ColourMult = (OnScreenY - 50.0f) * 8.0f;
                if (OnScreenY >= 80.0f && OnScreenY <= 390.0f)
                    ColourMult = 255.0f;
                ColourMult = MIN(ColourMult, 255.0f);
                textColor.alpha = ColourMult;
                statTextColor.alpha = ColourMult;
                DrawTextDirect(gGxtString, TA_Left, 1, textColor, true, CVector2D(210.0f, OnScreenY + 8.5f),
                               CVector2D(currentCategory == 0 ? 210.0f : 240.0f, 17.0f), false, NULL);
                if (CStats::m_ThisStatIsABarChart)
                {
                    // Clamp is inlined at percent's line (3957), not at DrawSlider's (the arm64 DWARF)
                    float percent = Clamp(CStats::GetStatValue(CStats::m_ThisStatIsABarChart) / 1000.0f, 0.0f, 1.0f);
                    DrawSlider(CVector2D(460.0f, OnScreenY + 8.5f), CVector2D(610.0f, OnScreenY + 25.5f), percent,
                               false, ColourMult, false);
                }
                else
                {
                    bool bSpecialCase = CMessages::GxtStringCompare(TheText.Get("STAT328"), gGxtString, 400) ||
                                        CMessages::GxtStringCompare(TheText.Get("ST_LAB0"), gGxtString, 400) ||
                                        CMessages::GxtStringCompare(TheText.Get("ST_LAB1"), gGxtString, 400) ||
                                        CMessages::GxtStringCompare(TheText.Get("ST_LAB2"), gGxtString, 400);
                    if (bSpecialCase)
                    {
                        GxtChar FullString[256];
                        CStats::ConstructStatLine(Line, currentCategory);
                        if (CMessages::GxtStringCompare(TheText.Get("STAT328"), gGxtString, 400))
                        {
                            switch (FindPlayerPed(-1)->GetWeaponSkill())
                            {
                            case WEAPONSKILL_STD:
                                GxtCharStrcpy(FullString, TheText.Get("WS_STD"));
                                break;
                            case WEAPONSKILL_PRO:
                                GxtCharStrcpy(FullString, TheText.Get("WS_PRO"));
                                break;
                            case WEAPONSKILL_POOR:
                                GxtCharStrcpy(FullString, TheText.Get("WS_POOR"));
                                break;
                            default:
                                GxtCharStrcpy(FullString, TheText.Get("WS_POOR"));
                                break;
                            }
                        }
                        else
                            GxtCharStrcpy(FullString, gGxtString2);
                        GxtChar Space[2];
                        AsciiToGxtChar(" ", Space);
                        GxtCharStrcat(FullString, Space);
                        CStats::ConstructStatLine(Line + 1, currentCategory);
                        GxtCharStrcat(FullString, gGxtString2);
                        if (FrontEndMenuManager.m_PrefsLanguage == LANGUAGE_RUSSIAN)
                            DrawTextDirect(FullString, TA_Right, 1, statTextColor, true,
                                           CVector2D(360.0f, OnScreenY + 8.5f), CVector2D(250.0f, 17.0f), false, NULL);
                        else
                            DrawTextDirect(FullString, TA_Right, 1, statTextColor, true,
                                           CVector2D(460.0f, OnScreenY + 8.5f), CVector2D(150.0f, 17.0f), false, NULL);
                        skipNextLine = true;
                    }
                    else if (CFont::GetStringWidth(gGxtString2, true, false) > 200.0f &&
                             (CMessages::GxtStringCompare(TheText.Get("NOSTUC"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("INSTUN"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("PRINST"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("DBINST"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("DBPINS"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("TRINST"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("PRTRST"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("QUINST"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("PQUINS"), gGxtString2, 400) ||
                              CMessages::GxtStringCompare(TheText.Get("NOSTUC"), gGxtString2, 400)))
                    {
                        DrawTextDirect(gGxtString2, TA_Right, 1, statTextColor, true,
                                       CVector2D(330.0f, OnScreenY + 8.5f + 17.0f), CVector2D(280.0f, 17.0f), false,
                                       NULL);
                        fLoopY += 17.0f;
                    }
                    else if (LinesWithStuff != 16 || Line != 1 || currentCategory != 2)
                    {
                        if (!skipNextLine)
                            DrawTextDirect(gGxtString2, TA_Right, 1, statTextColor, true,
                                           CVector2D(460.0f, OnScreenY + 8.5f), CVector2D(150.0f, 17.0f), false, NULL);
                        skipNextLine = false;
                    }
                }
            }
        }
        GxtChar UniText[80];
        sprintf(gString, "%d", CStats::FindCriminalRatingNumber());
        AsciiToGxtChar(gString, UniText);
        GxtCharStrcpy(gGxtString, CStats::FindCriminalRatingString());
        float fY = GetTitleSafeFontTop() > 449.5f ? 449.5f : GetTitleSafeFontTop();
        CVector2D bounds = DrawTextDirect(gGxtString, TA_Left, 3, CRGBA(240, 240, 240, 255), true,
                                          CVector2D(GetMenuLeft(), fY), CVector2D(200.0f, 18.0f), false, NULL);
        DrawTextDirect(UniText, TA_Left, 3, CRGBA(255, 255, 255, 255), true, CVector2D(bounds.y + 10.0f, fY),
                       CVector2D(200.0f, 18.0f), false, NULL);
        SelectScreen::Render(stackPos);
    }
};

class FlowScreen : public MenuScreen
{
protected:
    bool isPauseScreen;
    RwTexture *presentsTex;
    bool hasBriefs;
    RwTexture *curCharTex;
    RwTexture *newCharTex;
    float charCountdown;
    int panelFlip;
    float statsStart;
    float briefsEnd;
    int selectedItem;
    float curItemOffset;
    bool selectOnScroll;

public:
    struct MenuItem
    {
        RwTexture *itemTex;
        const char *text;
        void (*selected)();
    };

protected:
    OSArray<FlowScreen::MenuItem> items;
    CVector2D lastMouseCoords;
    float totalOffset;
    int timeClicked;

private:
    RwTexture *GetCharTex()
    {
        char buffer[256];
        sprintf(buffer, "menu_main%d", rand() % 4 + 1);
        RwTexture *ret = GetTexture(buffer);
        return ret;
    }

protected:
    void AddItem(const char *texName, const char *text, void (*whenSelected)())
    {
        MenuItem newItem;
        newItem.itemTex = GetTexture(texName);
        newItem.text = text;
        newItem.selected = whenSelected;
        items.Add(newItem);
    }

    FlowScreen(bool withBack, bool isPauseScreen)
        : MenuScreen(withBack),
          isPauseScreen(isPauseScreen)
    {
        if (!Menu_IsPlayingGame(true) || gMobileMenu.InitializedForSignOut)
        {
            presentsTex = GetTexture("menu_mainpresents");
            hasBriefs = false;
            curCharTex = GetCharTex();
            newCharTex = NULL;
            do
            {
                DestroyTexture(newCharTex);
                newCharTex = GetCharTex();
            } while (newCharTex == curCharTex);
            charCountdown = CHAR_ART_COUNTDOWN;
            panelFlip = rand() % 3;
        }
        else
        {
            presentsTex = NULL;
            curCharTex = newCharTex = NULL;
            hasBriefs = CMessages::PreviousBriefs[0].pMessage != NULL;
        }
        selectedItem = 0;
        curItemOffset = 0.0f;
        selectOnScroll = false;
    }

    virtual ~FlowScreen()
    {
        DestroyTexture(curCharTex);
        DestroyTexture(newCharTex);
        DestroyTexture(presentsTex);
        for (unsigned int i = 0; i < items.n(); i++)
            DestroyTexture(items[i].itemTex);
    }

    static void OnBriefs() { PushScreen(new BriefScreen, false); }

    static void OnStats() { PushScreen(new StatsScreen, false); }

    virtual void SetPreviousScreen(MenuScreen *previous)
    {
        // carry on the previous flow screen's background character (and its fade), so it doesn't change between them
        if (previous->IsFlowScreen())
        {
            FlowScreen *prevF = (FlowScreen *)previous;

            RwTexture *toDelete[2] = {curCharTex, newCharTex};
            curCharTex = prevF->curCharTex;
            newCharTex = prevF->newCharTex;

            if (curCharTex)
                curCharTex->refCount++;

            if (newCharTex)
                newCharTex->refCount++;

            DestroyTexture(toDelete[0]);
            DestroyTexture(toDelete[1]);

            charCountdown = prevF->charCountdown;
            panelFlip = prevF->panelFlip;
        }
    }

    virtual bool IsFlowScreen() { return true; }

public:
    virtual bool IsFlow() { return true; }
    virtual bool IsPauseScreen() { return isPauseScreen; }
    virtual void Update(float deltaTime)
    {
        bool IsControllerUser;
        int startSelect = selectedItem;

        if (LeftPressed())
        {
            selectOnScroll = false;
            selectedItem--;
            if (selectedItem < 0)
            {
                selectedItem = 0;
                PlayErrorSound();
            }
        }
        if (RightPressed())
        {
            selectOnScroll = false;
            selectedItem++;
            if (selectedItem >= items.n())
            {
                selectedItem--;
                PlayErrorSound();
            }
        }

        if (SelectPressed() && gMobileMenu.GetOpacity() >= 1.0f)
        {
            selectOnScroll = false;
            items[selectedItem].selected();
            PlaySelectSound();
            return;
        }
        if (hasBack && BackPressed() && gMobileMenu.GetOpacity() >= 1.0f)
        {
            selectOnScroll = false;
            OnBack();
            PlayBackSound();
            return;
        }

        float offsetSpeed = (selectedItem - curItemOffset) * 0.1f;

        if (gMobileMenu.pointerMode)
        {
            if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonPressed)
            {
                selectOnScroll = false;
                timeClicked = OS_TimeMS();
                totalOffset = 0.0f;
            }
            else if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonDown)
            {
                float offset = (lastMouseCoords.x - gMobileMenu.pointerCoords[lastDevice].x) * 0.007f;
                offsetSpeed = 0.0f;
                totalOffset += fabs(offset);
                curItemOffset = Clamp(curItemOffset + offset, -1.0f, items.n() + 1.0f);
                selectedItem = (int)(curItemOffset + 0.5f);
            }
            else if (gMobileMenu.pointerState[lastDevice] == OSPS_ButtonReleased)
            {
                // a short swipe moves on to the next item that way; a quick tap on the row of items moves one (and
                // then selects it) or two items, or selects the one in the middle
                if (totalOffset > 0.15f && totalOffset < 0.5f)
                {
                    if (selectedItem != (int)(curItemOffset + 0.85f))
                        selectedItem = (int)(curItemOffset + 0.85f);
                    else if (selectedItem != (int)(curItemOffset + 0.15f))
                        selectedItem = (int)(curItemOffset + 0.15f);
                }
                else if (totalOffset < 0.1f && OS_TimeMS() - timeClicked < 200 &&
                         gMobileMenu.pointerCoords[lastDevice].y > 320.0f)
                {
                    float x = gMobileMenu.pointerCoords[lastDevice].x;
                    if (x < 120.0f)
                        selectedItem -= 2;
                    else if (x < 240.0f)
                    {
                        selectedItem--;
                        selectOnScroll = true;
                    }
                    else if (x > 520.0f)
                        selectedItem += 2;
                    else if (x > 400.0f)
                    {
                        selectedItem++;
                        selectOnScroll = true;
                    }
                    else
                    {
                        items[selectedItem].selected();
                        PlaySelectSound();
                        return;
                    }
                }
            }
            else if (fabs(offsetSpeed) < 0.003f && selectOnScroll)
            {
                selectOnScroll = false;
                items[selectedItem].selected();
                PlaySelectSound();
                return;
            }
        }

        if (selectedItem < 0)
            selectedItem = 0;
        else if (selectedItem > items.n() - 1)
            selectedItem = items.n() - 1;

        if (startSelect != selectedItem)
            PlayNavSound();

        lastMouseCoords = gMobileMenu.pointerCoords[lastDevice];

        curItemOffset += offsetSpeed;
        MenuScreen::Update(deltaTime);

        if (!Menu_IsPlayingGame(true) || gMobileMenu.InitializedForSignOut)
        {
            charCountdown -= deltaTime * 0.35f;
            if (charCountdown < 0.0f)
            {
                panelFlip = rand() % 3;
                charCountdown = CHAR_ART_COUNTDOWN;
                RwTextureDestroy(curCharTex);
                curCharTex = newCharTex;
                newCharTex = NULL;
                do
                {
                    DestroyTexture(newCharTex);
                    newCharTex = GetCharTex();
                } while (newCharTex == curCharTex);
            }
        }

        TextureDatabaseRuntime::UpdateStreaming(deltaTime, true);
    }
    virtual void GainedFocus() { curItemOffset = selectedItem; }
    // the quad twice at two thirds of its alpha, a quarter pixel up-left and down-right: softened edges
    void DrawFeatheredQuad(CVector2D *coords, CRGBA *colors)
    {
        float halfPixelX = MENU_WIDTH / OS_ScreenGetWidth() * 0.25f;
        float halfPixelY = MENU_HEIGHT / OS_ScreenGetHeight() * 0.25f;
        for (int i = 0; i < 4; i++)
        {
            colors[i].alpha = colors[i].alpha * 2 / 3;
            coords[i].x -= halfPixelX;
            coords[i].y -= halfPixelY;
        }
        CVector2D tempCoords[4] = {coords[0], coords[1], coords[2], coords[3]};
        DrawQuad(tempCoords, colors);
        for (int i = 0; i < 4; i++)
        {
            coords[i].x += halfPixelX * 2.0f;
            coords[i].y += halfPixelY * 2.0f;
        }
        DrawQuad(coords, colors);
    }
    virtual void Render(int stackPos)
    {
        const CVector2D circleCenter(MENU_HALF_WIDTH, -700.0f);
        static const float circleInnerRadius = 1050.0f;
        static const float circleOuterRadius = 1130.0f;
        static const float itemAngle = 0.12f;
        static const float spacing = 0.1f;
        static const float thickness = 5.0f;

        if (!Menu_IsPlayingGame(true) || gMobileMenu.InitializedForSignOut)
        {
            // The DWARF gives fTop 7.0f and fHeight 12.0f: the sprite's top and height (where they're used is a
            // guess; the pieces below are drawn from 0 to 360)
            float fTop = 7.0f;
            float fHeight = 12.0f;

            DrawSprite(presentsTex, CRGBA(255, 255, 255, 255), CVector2D(230.0f, fTop),
                       CVector2D(410.0f, fTop + fHeight), stackPos > 0);

            float pieceAlphas[3][6] = {
                {
                    Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.125f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.25f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.375f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.625f) * 2.0f, 0.0f, 1.0f),
                },
                {
                    Clamp((charCountdown - 0.625f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.375f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.25f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.125f) * 2.0f, 0.0f, 1.0f),
                    Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                },
                {
                    Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.25f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.5f) * 2.0f, 0.0f, 1.0f),
                    Clamp((charCountdown - 0.25f) * 2.0f, 0.0f, 1.0f),
                    Clamp(charCountdown * 2.0f, 0.0f, 1.0f),
                },
            };

            float pieceU[6][4] = {
                {0.0f, 0.125f, 0.0f, 0.217f}, {0.125f, 0.337f, 0.217f, 0.402f}, {0.337f, 0.5f, 0.402f, 0.5f},
                {0.5f, 0.661f, 0.5f, 0.596f}, {0.661f, 0.874f, 0.596f, 0.78f},  {0.874f, 1.0f, 0.78f, 1.0f},
            };

            float fPaddingY = 0.0f;
            float fPaddingX = 0.0f;
            CVector2D startXY(fPaddingX, fPaddingY);
            CVector2D sizeXY(MENU_WIDTH - fPaddingX * 2.0f, 360.0f);

            for (int i = 0; i < 6; i++)
            {
                float curAlpha = MAX(MIN(pieceAlphas[panelFlip][i] * 4.0f - 0.5f, 1.0f), 0.0f);
                float newAlpha =
                    pieceAlphas[panelFlip][i] > 0.25f ? 1.0f - (pieceAlphas[panelFlip][i] / 0.8f - 0.25f) : 1.0f;
                for (int j = 0; j < 2; j++)
                {
                    CRGBA color(255, 255, 255, (j == 0 ? curAlpha : newAlpha) * 255.0f);
                    CRGBA colors[4] = {
                        color,
                        color,
                        color,
                        color,
                    };
                    CVector2D coords[4] = {
                        startXY + CVector2D(pieceU[i][0] * sizeXY.x, 0.0f),
                        startXY + CVector2D(pieceU[i][1] * sizeXY.x, 0.0f),
                        startXY + CVector2D(pieceU[i][2] * sizeXY.x, sizeXY.y),
                        startXY + CVector2D(pieceU[i][3] * sizeXY.x, sizeXY.y),
                    };
                    CVector2D uvs[4] = {
                        CVector2D(pieceU[i][0], 0.0f),
                        CVector2D(pieceU[i][1], 0.0f),
                        CVector2D(pieceU[i][2], 1.0f),
                        CVector2D(pieceU[i][3], 1.0f),
                    };
                    if (colors[0].alpha != 0)
                        DrawSprite(j == 0 ? curCharTex : newCharTex, coords, uvs, colors, stackPos > 0);
                }
            }
        }

        if (!Menu_IsPlayingGame(true) && gMobileMenu.IsMainMenuScreen() && CHID::Implements(HID_MAPPING_MENU_ACCEPT) &&
            CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD)
        {
            float virtualX =
                ScreenToMenu(
                    CVector2D(RsGlobal.screenWidth - MAX(RsGlobal.screenWidth * 0.0f, MENU_SCREEN_MARGIN), 0.0f))
                    .x;
            // The DWARF gives atY 456.0f; the offsets from it are a guess
            float atY = 456.0f;
            CVector2D lr = DrawText("FEH_SEL", TA_Right, 0, CRGBA(255, 255, 255, 255), true,
                                    CVector2D(virtualX - 120.0f, atY - 25.0f), CVector2D(120.0f, 27.0f), false);
            CVector2D vecUVul(0.0f, 0.0f);
            CVector2D vecUVlr(1.0f, 1.0f);
            if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_ACCEPT, &vecUVul, &vecUVlr))
                DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255), CVector2D(lr.x - 25.0f, atY - 20.0f),
                           CVector2D(lr.x - 5.0f, atY), vecUVul, vecUVlr);
        }

        for (int i = 0; i < items.n(); i++)
        {
            float relOffset = i - curItemOffset;
            float itemAsFloat = relOffset + relOffset * spacing;
            float leftAngle = (itemAsFloat - 0.45f) * itemAngle;
            float rightAngle = (itemAsFloat + 0.45f) * itemAngle;
            float absOffsetL = MIN(fabs(relOffset - 0.4f), 2.0f);
            float absOffsetR = MIN(fabs(relOffset + 0.4f), 2.0f);
            float iconAbsAmt = MIN(fabs(relOffset), 2.0f);
            CRGBA iconColor(255, 255, 255, 254.0f - iconAbsAmt * 127.0f);
            float angleSelectOffset = MIN(fabs(relOffset), 1.0f) * 0.8f;
            float leftAngleOuter = (itemAsFloat - (0.5f - (angleSelectOffset + 0.025f) * spacing)) * itemAngle;
            float rightAngleOuter = (itemAsFloat + (0.5f - (angleSelectOffset + 0.025f) * spacing)) * itemAngle;

            CVector2D ul(sin(leftAngle) * circleInnerRadius + circleCenter.x,
                         cos(leftAngle) * circleInnerRadius + circleCenter.y + absOffsetL * thickness);
            CVector2D ur(sin(rightAngle) * circleInnerRadius + circleCenter.x,
                         cos(rightAngle) * circleInnerRadius + circleCenter.y + absOffsetR * thickness);
            CVector2D ll(sin(leftAngleOuter) * circleOuterRadius + circleCenter.x,
                         cos(leftAngleOuter) * circleOuterRadius + circleCenter.y);
            CVector2D lr(sin(rightAngleOuter) * circleOuterRadius + circleCenter.x,
                         cos(rightAngleOuter) * circleOuterRadius + circleCenter.y);

            CRGBA curColorL =
                i == selectedItem ? CRGBA(240, 240, 240, 255) : CRGBA(180, 180, 180, 254.0f - absOffsetL * 127.0f);
            CRGBA curColorR =
                i == selectedItem ? CRGBA(240, 240, 240, 255) : CRGBA(180, 180, 180, 254.0f - absOffsetR * 127.0f);

            {
                CRGBA color[4] = {
                    curColorL,
                    curColorR,
                    curColorL,
                    curColorR,
                };
                CVector2D coords[4] = {
                    ul + CVector2D(-1.7f, -1.7f),
                    ur + CVector2D(1.7f, -1.7f),
                    ul + CVector2D(-1.7f, 1.7f),
                    ur + CVector2D(1.7f, 1.7f),
                };
                DrawFeatheredQuad(coords, color);
            }
            {
                CRGBA color[4] = {
                    curColorL,
                    curColorL,
                    CRGBA(0, 0, 0, 0),
                    CRGBA(0, 0, 0, 0),
                };
                CVector2D upperDir = ur - ul;
                upperDir.Normalise();
                CVector2D coords[4] = {
                    ul + CVector2D(-1.7f, 1.7f),
                    ul + CVector2D(-1.7f, 1.7f) + upperDir * 1.7f * 2.0f,
                    ll + CVector2D(-1.7f, 1.7f),
                    ll + CVector2D(1.7f, 1.7f),
                };
                DrawFeatheredQuad(coords, color);
            }
            {
                CRGBA color[4] = {
                    curColorR,
                    curColorR,
                    CRGBA(0, 0, 0, 0),
                    CRGBA(0, 0, 0, 0),
                };
                CVector2D upperDir = ur - ul;
                upperDir.Normalise();
                CVector2D coords[4] = {
                    ur + CVector2D(1.7f, 1.7f) - upperDir * 1.7f * 2.0f,
                    ur + CVector2D(1.7f, 1.7f),
                    lr + CVector2D(-1.7f, 1.7f),
                    lr + CVector2D(1.7f, 1.7f),
                };
                DrawFeatheredQuad(coords, color);
            }

            {
                CVector2D iconCenter = (ul + ur + ll + lr) * 0.25f;
                CVector2D iconSize = i == selectedItem ? CVector2D(21.0f, 21.0f) : CVector2D(18.0f, 18.0f);
                DrawSprite(items[i].itemTex, iconColor, iconCenter - iconSize, iconCenter + iconSize, false);
            }

            if (iconAbsAmt < 0.5f)
            {
                float fadeAmt = (1.0f - iconAbsAmt * 2.0f) * (1.0f - iconAbsAmt * 2.0f);
                float fY = MIN(GetTitleSafeFontTop(), 438.0f);
                DrawText(items[i].text, TA_Center, 0, CRGBA(240, 240, 240, fadeAmt * 255.0f), false,
                         CVector2D(0.0f, fY), CVector2D(MENU_WIDTH, 27.0f), false);
            }
        }

        if (Menu_IsPlayingGame(true) || gMobileMenu.InitializedForSignOut)
        {
            // the bar fades out as the map fades in
            float tempOpacity = opacity;
            opacity = 1.0f - mapModeOpacity;
            statsStart = ScreenToMenu(CVector2D(0.0f, 0.0f)).x;
            briefsEnd = ScreenToMenu(CVector2D(RsGlobal.screenWidth, 0.0f)).x;
            CRGBA cols[4] = {
                CRGBA(0, 0, 0, 128),
                CRGBA(0, 0, 0, 128),
                CRGBA(0, 0, 0, 0),
                CRGBA(0, 0, 0, 0),
            };
            DrawQuad(CVector2D(statsStart, 0.0f), CVector2D(briefsEnd, 50.0f), cols);

            if (Menu_IsPlayingGame(true) && !gMobileMenu.InitializedForSignOut)
            {
                if (CHID::GetInputType() == HID_INPUT_TYPE_TOUCH)
                    DrawText("MOB_VWM", TA_Center, 2, CRGBA(224, 224, 224, 255), true,
                             CVector2D(0.0f, MAX(RsGlobal.screenHeight * 0.0f, 15.0f)), CVector2D(MENU_WIDTH, 21.0f),
                             false);
                else if (CHID::GetInputType() == HID_INPUT_TYPE_KEYBOARD)
                    DrawText("MOB_VW2", TA_Center, 2, CRGBA(224, 224, 224, 255), true,
                             CVector2D(0.0f, MAX(RsGlobal.screenHeight * 0.0f, 15.0f)), CVector2D(MENU_WIDTH, 21.0f),
                             false);
                else if (CHID::GetInputType() == HID_INPUT_TYPE_JOYPAD)
                {
                    float virtualX = ScreenToMenu(CVector2D(MAX(RsGlobal.screenWidth * 0.0f, 20.0f), 0.0f)).x;
                    float fY = MIN(GetTitleSafeFontTop(), 438.0f);
                    if (CHID::Implements(HID_MAPPING_MENU_MAP))
                    {
                        // DrawText returns the text's left and right ends: the button's sprite goes after it
                        CVector2D vecText = DrawText("FEH_MAP", TA_Left, 0, CRGBA(240, 240, 240, 255), true,
                                                     CVector2D(virtualX, fY), CVector2D(120.0f, 27.0f), false);
                        CVector2D vecUVul(0.0f, 0.0f);
                        CVector2D vecUVlr(1.0f, 1.0f);
                        if (CSprite2d *pSprite = CHID::GetHelpSprite(NULL, HID_MAPPING_MENU_MAP, &vecUVul, &vecUVlr))
                            DrawSprite(pSprite->mpTexture, CRGBA(255, 255, 255, 255),
                                       CVector2D(vecText.y + 5.0f, fY + 5.0f),
                                       CVector2D(vecText.y + 25.0f, 463.0f),  // 463: a constant in the original
                                       vecUVul, vecUVlr);
                    }
                    else
                        DrawText("MOB_VWM", TA_Center, 2, CRGBA(224, 224, 224, 255), true,
                                 CVector2D(0.0f, MAX(RsGlobal.screenHeight * 0.0f, 15.0f)),
                                 CVector2D(MENU_WIDTH, 21.0f), false);
                }
            }
            opacity = tempOpacity;
        }

        MenuScreen::Render(stackPos);
    }
    virtual void OnBack() { PopScreen(false); }
};

class SettingsScreen : public FlowScreen
{
public:
    static void OnAdjustControls()
    {
        AddMenuStat(eRedefineControls, 1);
        PushScreen(new ControlsScreen, false);
    }

    static void OnGameOptions()
    {
        AddMenuStat(eGame, 1);
        PushScreen(new GameScreen, false);
    }

    static void OnDisplayOptions()
    {
        AddMenuStat(eDisplaySetup, 1);
        PushScreen(new DisplayScreen, false);
    }

    static void OnSoundOptions()
    {
        AddMenuStat(eAudioSetup, 1);
        PushScreen(new AudioScreen, false);
    }

    static void OnLanguageOptions()
    {
        AddMenuStat(eLanguage, 1);
        PushScreen(new LanguageScreen, false);
    }

    virtual void OnBack()
    {
        Menu_SaveSettings();
        MenuScreen::OnBack();
    }

    SettingsScreen()
        : FlowScreen(true, false)
    {
        AddItem("menu_maincontrols", "FEC_RED", OnAdjustControls);
        AddItem("menu_mainsettings", "FEH_LOA", OnGameOptions);
        AddItem("menu_maindisplay", "FEO_DIS", OnDisplayOptions);
        AddItem("menu_mainaudio", "FEO_AUD", OnSoundOptions);
        AddItem("menu_mainlanguage", "FEO_LAN", OnLanguageOptions);
    }
};

class StartGameScreen : public FlowScreen
{
public:
    static void OnNewGameConfirm(void *);

    static void OnNewGameCheck() { OnNewGame(); }

    static void OnNewGame()
    {
        Menu_NewGame();
        if (Menu_IsPlayingGame(true))
            Menu_DrawLoadScreen(true, 0);
        gMobileMenu.Exit();
        gMobileMenu.CurrentGameNotResumable = false;
    }

    static void OnLoadGame()
    {
        UpdateCloudSaves();
        Menu_PopulateSaves(false);
        AddMenuStat(eNewGame, 1);
        PushScreen(new LoadScreen(Menu_IsPlayingGame(true)), false);
    }

    static void OnDeleteGame()
    {
        AddMenuStat(eDeleteGame, 1);
        PushScreen(new DeleteScreen, false);
    }

    StartGameScreen()
        : FlowScreen(true, false)
    {
        AddItem("menu_mainplay", "FES_NGA", OnNewGameCheck);
        AddItem("menu_mainresume", "FET_LG", OnLoadGame);
        AddItem("menu_maindelete", "FES_DEL", OnDeleteGame);
    }
};

class MainMenuScreen : public FlowScreen
{
public:
    static void OnResume()
    {
        AddMenuStat(eMenuResume, 1);
        if (!Menu_IsPlayingGame(true) && CGenericGameStorage::CheckSlotDataValid(lastSaveForResume, true))
        {
            Menu_LoadSlot(lastSaveForResume);
            gMobileMenu.Exit();
        }
        else
            gMobileMenu.Exit();
        gMobileMenu.CurrentGameNotResumable = false;
    }

    static void OnStartGame()
    {
        AddMenuStat(eStartGame, 1);
        Menu_PopulateSaves(false);
        bool haveSave = Menu_IsPlayingGame(true) && !gMobileMenu.CurrentGameNotResumable;
        for (int i = 0; i < 9 - GameToSKip; i++)
        {
            if (CGenericGameStorage::GetSlot(i) == SLOT_FILLED)
            {
                haveSave = true;
                break;
            }
        }
        if (haveSave)
            PushScreen(new StartGameScreen, true);
        else
        {
            Menu_NewGame();
            gMobileMenu.Exit();
        }
    }

    static void OnSettings()
    {
        AddMenuStat(eOptions, 1);
        PushScreen(new SettingsScreen, true);
    }

    static void OnConfirmExit();
    static void OnExitGame(void *);

    static void OnExit() { RsGlobal.quit = true; }

    bool HasCPSave()
    {
        // Resume continues the newer of the checkpoint save (slot 9) and the autosave (slot 8)
        if (lastSaveForResume == -1)
        {
            char fileName[260];
            PcSaveHelper.GenerateGameFilename(9, fileName);
            long long cpFileTime = OS_FileGetDate(OSFDA_User, fileName);
            PcSaveHelper.GenerateGameFilename(8, fileName);
            long long autoFileTime = OS_FileGetDate(OSFDA_User, fileName);
            lastSaveForResume = 8;
            if (autoFileTime == 0 && cpFileTime == 0)
                lastSaveForResume = 9;
            if (cpFileTime > autoFileTime)
                lastSaveForResume = 9;
        }
        return CGenericGameStorage::CheckSlotDataValid(lastSaveForResume, true);
    }

    MainMenuScreen(bool isPause)
        : FlowScreen(isPause, isPause)
    {
        AddAllItems();
    }
    void AddAllItems()
    {
        if (isPauseScreen)
        {
            AddItem("menu_mainresume", "FEP_RES", OnResume);
            AddItem("menu_mainsettings", "FEP_OPT", OnSettings);
            AddItem("menu_mainstats", "FEH_STA", OnStats);
            if (CMessages::PreviousBriefs[0].pMessage)
                AddItem("menu_mainbriefs", "FEH_BRI", OnBriefs);
            AddItem("menu_mainplay", "FEP_STG", OnStartGame);
        }
        else
        {
            if (HasCPSave())
                AddItem("menu_mainresume", "FEP_RES", OnResume);
            AddItem("menu_mainplay", "FEP_STG", OnStartGame);
            AddItem("menu_mainsettings", "FEP_OPT", OnSettings);
        }
        AddItem("menu_mainquit", "FEP_QUI", OnExit);
    }

    virtual void OnBack()
    {
        if (isPauseScreen)
            gMobileMenu.Exit();
        else
            OnExit();
    }

    virtual void Update(float deltaTime)
    {
        if (!isPauseScreen && LIB_KeyboardState(KK_ESCAPE) == OSPS_ButtonDown)
            OnExit();
        else
            FlowScreen::Update(deltaTime);
    }
};

MobileMenu gMobileMenu;

void MobileMenu::Initialize()
{
    if (RsGlobal.screenHeight == 0)
    {
        RsGlobal.screenHeight = 1125;
        RsGlobal.screenWidth = 2436;
    }
    bgUVSize = CalcBGUVSize();
    do
    {
        bgStartCoords = bgCurCoords = GetRandomBGCoords();
        bgTargetCoords = GetRandomBGCoords();
    } while ((bgStartCoords - bgTargetCoords).Magnitude() < 0.35f);
    bgCurCoords += (bgTargetCoords - bgCurCoords).Normal() * 0.15f;
}

MobileMenu::MobileMenu()
{
    pendingScreen = NULL;
    bgTex = NULL;
    WantsToLoad = false;
    NEW_MAP_SCALE = 1100.0f;
    MAP_OFFSET_X = MENU_HALF_WIDTH;
    MAP_OFFSET_Y = 224.0f;
    isMapMode = false;
    CurrentGameNotResumable = false;
    InitializedForSignOut = false;
    InitGameVars();
    pointerMode = true;
}

void MobileMenu::Render()
{
    if (!IsActive())
        return;

    if (emu_IsAltRenderTarget())
        emu_FlushAltRenderTarget();

    CRGBA FadeToBlack[4] = {
        CRGBA(0, 0, 0, 0),
        CRGBA(0, 0, 0, 0),
        CRGBA(0, 0, 0, 255),
        CRGBA(0, 0, 0, 255),
    };
    CRGBA AllBlack[4] = {
        CRGBA(0, 0, 0, 255),
        CRGBA(0, 0, 0, 255),
        CRGBA(0, 0, 0, 255),
        CRGBA(0, 0, 0, 255),
    };

    const bool isMapScreen = screenStack.n() != 0 && screenStack.Last()->IsFlow() && Menu_IsPlayingGame(true) &&
                             !gMobileMenu.InitializedForSignOut;
    if (isMapScreen)
    {
        Menu_MapRender();
        PrepareToRender();

        if (mapModeOpacity < 1.0f)
        {
            for (int i = 0; i < 4; i++)
            {
                FadeToBlack[i].alpha *= 1.0f - mapModeOpacity;
                AllBlack[i].alpha *= 1.0f - mapModeOpacity;
            }
            DrawQuad(CVector2D(0.0f, 0.0f), CVector2D(RsGlobal.screenWidth, RsGlobal.screenHeight * 0.85f),
                     FadeToBlack);
            DrawQuad(CVector2D(0.0f, RsGlobal.screenHeight * 0.85f),
                     CVector2D(RsGlobal.screenWidth, RsGlobal.screenHeight), AllBlack);
        }

        if (mapModeOpacity > 0.0f)
        {
            float oldOpacity = screenStack.Last()->opacity;
            screenStack.Last()->opacity = mapModeOpacity;
            screenStack.Last()->DrawBack(true);
            screenStack.Last()->opacity = oldOpacity;
        }
    }
    else
    {
        PrepareToRender();
        float startDistance = (bgCurCoords - bgStartCoords).Magnitude();
        float endDistance = (bgCurCoords - bgTargetCoords).Magnitude();
        float blackAmt = MIN(startDistance * 35.0f, 1.0f) * MIN(endDistance * 25.0f, 1.0f);
        DrawSprite(bgTex, CRGBA(blackAmt * 50.0f, blackAmt * 50.0f, blackAmt * 50.0f, 255), CVector2D(0.0f, 0.0f),
                   CVector2D(RsGlobal.screenWidth, RsGlobal.screenHeight), bgCurCoords, bgCurCoords + bgUVSize);
        DrawQuad(CVector2D(0.0f, 0.0f), CVector2D(RsGlobal.screenWidth, RsGlobal.screenHeight), FadeToBlack);
    }

    if (CAdjustableHUD::GetInstance())
    {
        CVector2D ul = MenuToScreen(CVector2D(-107.0f, 0.0f));
        CVector2D lr = MenuToScreen(CVector2D(747.0f, MENU_HEIGHT));
        ul.y = CAdjustableHUD::GetTopAreaHeight();
        lr.y = RsGlobal.screenHeight - RsGlobal.screenHeight * 0.067f;

        RwTexture *backTex =
            CAdjustableHUD::GetInstance()->GetMode() == ADJUSTMENT_MODE_ON_FOOT ? controlsBack : controlsBack2;

        DrawSprite(backTex, CRGBA(128, 128, 128, 255), CVector2D(ul.x, 0.0f), CVector2D(lr.x, ul.y),
                   CVector2D(0.0f, 0.0f), CVector2D(1.0f, 0.235f));
        DrawSprite(backTex, CRGBA(255, 255, 255, 255), ul, lr, CVector2D(0.0f, 0.235f), CVector2D(1.0f, 0.933f));
        DrawSprite(backTex, CRGBA(128, 128, 128, 255), CVector2D(ul.x, lr.y), CVector2D(lr.x, RsGlobal.screenHeight),
                   CVector2D(0.0f, 0.933f), CVector2D(1.0f, 1.0f));

        CAdjustableHUD::GetInstance()->Draw();
        return;
    }

    if (screenStack.n() != 0 && (!isMapMode || screenStack.Last()->opacity > 0.0f))
        screenStack.Last()->Render(screenStack.n() - 1);

    CFont::RenderFontBuffer();

    CWidget::DrawTitleSafeArea();
}

CVector2D MobileMenu::CalcBGUVSize()
{
    return CVector2D(RsGlobal.screenWidth * 0.4f / RsGlobal.screenHeight, 0.4f);
}

CVector2D MobileMenu::GetRandomBGCoords()
{
    return CVector2D(CGeneral::GetRandomNumberInRange(0.0f, 1.0f - bgUVSize.x),
                     CGeneral::GetRandomNumberInRange(0.0f, 1.0f - bgUVSize.y));
}

void MobileMenu::ClampBGCoords(CVector2D &toClamp)
{
    if (toClamp.x + bgUVSize.x > 1.0f)
        toClamp.x = 1.0f - bgUVSize.x;
    if (toClamp.y + bgUVSize.y > 1.0f)
        toClamp.y = 1.0f - bgUVSize.y;
}

// Shows the screen waiting for the top one to fade out: the one below the top means going back (the top is deleted),
// any other is pushed
void MobileMenu::ProcessPending()
{
    if (screenStack.n() >= 2 && pendingScreen == screenStack[screenStack.n() - 2])
    {
        delete screenStack.Pop();
        screenStack.Last()->GainedFocus();
    }
    else
    {
        screenStack.Add(pendingScreen);
        pendingScreen->GainedFocus();
        if (pointerMode)
            pointerMode = false;
    }
    pendingScreen = NULL;
}

void MobileMenu::PopAllScreens()
{
    while (screenStack.n() != 0)
        RemoveTopScreen(true, false);
}

void MobileMenu::Update()
{
    if (screenStack.n() == 0 && !pendingScreen)
    {
        if (CPad::GetPad(0)->GetEscapeJustDown() && !CCutsceneMgr::IsCutsceneRunning())
            InitForPause();
        return;
    }

    static double lastTime;
    double curTime = OS_TimeAccurate();
    double elapsed = curTime - lastTime;
    if (elapsed > 0.1f || elapsed < 0.0)
        elapsed = 0.0;
    lastTime = curTime;
    float deltaTime = elapsed;

    // The background pans slowly between two random spots of its texture at least 0.35 apart (Render dims it near
    // either end), then picks a new pair
    bgUVSize = CalcBGUVSize();
    ClampBGCoords(bgCurCoords);
    ClampBGCoords(bgTargetCoords);
    const float UVSpeed = deltaTime * 0.009f;
    if ((bgCurCoords - bgTargetCoords).Magnitude() > UVSpeed)
        bgCurCoords += (bgTargetCoords - bgCurCoords).Normal() * UVSpeed;
    else
    {
        do
        {
            bgStartCoords = bgCurCoords = GetRandomBGCoords();
            bgTargetCoords = GetRandomBGCoords();
        } while ((bgStartCoords - bgTargetCoords).Magnitude() < 0.35f);
    }

    // Pointer mode (the menu follows the pointer) starts when a pointer moves or presses, and ends on a direction
    // key or pad press; outside it, a pointer that doesn't move reads as up
    bool mouseMoved = false;
    isMouse = OS_PointerGetType(0) == OSPD_Mouse;
    for (int i = 0; i < 4; i++)
    {
        int coord1, coord2;
        LIB_PointerGetCoordinates(i, &coord1, &coord2, NULL);
        OSPointerState state = LIB_PointerGetButton(i, 0);
        if (state == OSPS_ButtonPressed || state == OSPS_ButtonDown)
            lastDevice = i;
        CVector2D coords = ScreenToMenu(CVector2D(coord1, coord2));
        if (!pointerMode)
        {
            if ((coords - pointerCoords[i]).MagnitudeSqr() > 1.0f)
            {
                pointerCoords[i] = coords;
                mouseMoved = true;
                pointerState[i] = LIB_PointerGetButton(i, 0);
            }
            else
            {
                pointerState[i] = OSPS_ButtonUp;
                continue;
            }
        }
        else
        {
            pointerCoords[i] = coords;
            pointerState[i] = LIB_PointerGetButton(i, 0);
        }
        if (pointerState[i] == OSPS_ButtonPressed)
            pointerPress[i] = OS_TimeMS();
    }

    if (!pointerMode)
    {
        if (mouseMoved || pointerState[lastDevice] == OSPS_ButtonPressed)
            pointerMode = true;
    }
    else if (!mouseMoved && (LeftPressed() || RightPressed() || UpPressed() || DownPressed()))
        pointerMode = false;

    if (CAdjustableHUD::GetInstance())
    {
        CAdjustableHUD::GetInstance()->Update();
        return;
    }

    if (pendingScreen)
    {
        if (screenStack.n() == 0 || screenStack.Last()->GetOpacity() == 0.0f)
            ProcessPending();
        else
        {
            MenuScreen *toFade = screenStack.Last();
            toFade->opacity += deltaTime * -5.0f;
            if (toFade->GetOpacity() < 0.0f)
                toFade->opacity = 0.0f;
        }
    }
    else if (!isMapMode)
        screenStack.Last()->Update(deltaTime);

    const bool isMapScreen = screenStack.n() != 0 && screenStack.Last()->IsFlow() && Menu_IsPlayingGame(true) &&
                             (pendingScreen == NULL || pendingScreen->IsFlow()) && !gMobileMenu.InitializedForSignOut;
    if (isMapScreen)
    {
        if (isMapMode)
        {
            MenuScreen *toFade = screenStack.Last();
            toFade->opacity -= deltaTime * 5.0f;
            toFade->opacity = MAX(toFade->opacity, 0.0f);
            mapModeOpacity = Clamp(mapModeOpacity + deltaTime * 5.0f, 0.0f, 1.0f);
            Menu_MapUpdate(deltaTime);
            if (CHID::IsReleased(HID_MAPPING_MENU_MAP) || CHID::IsReleasedPositive(HID_MAPPING_MENU_MAP) ||
                BackPressed())
            {
                isMapMode = false;
                PlayBackSound();
            }
        }
        else
        {
            mapModeOpacity = Clamp(mapModeOpacity + deltaTime * -5.0f, 0.0f, 1.0f);
            if (CHID::IsReleased(HID_MAPPING_MENU_MAP) || CHID::IsReleasedPositive(HID_MAPPING_MENU_MAP) ||
                PointerClicked() && pointerCoords[lastDevice].y < 320.0f)
            {
                isMapMode = true;
                PlaySelectSound();
            }
        }
    }
    else
        mapModeOpacity = Clamp(mapModeOpacity + deltaTime * -5.0f, 0.0f, 1.0f);

    CHID::CheckForInputChange();
}

void MobileMenu::AddScreen(MenuScreen *toAdd, bool immediate)
{
    if (pendingScreen)
        ProcessPending();
    if (immediate)
    {
        screenStack.Add(toAdd);
        toAdd->GainedFocus();
    }
    else
        pendingScreen = toAdd;
}

bool MobileMenu::IsMainMenuScreen()
{
    return screenStack.n() == 1;
}

void MobileMenu::RemoveTopScreen(bool immediate, bool dontExit)
{
    if (screenStack.n() == 0)
        return;
    if (pendingScreen)
        ProcessPending();
    if (immediate || screenStack.n() == 1)
    {
        delete screenStack.Pop();
        if (screenStack.n() != 0)
            screenStack.Last()->GainedFocus();
        else if (!dontExit)
            Exit();
    }
    else
        pendingScreen = screenStack[screenStack.n() - 2];
}

void MobileMenu::Load()
{
    OS_ServiceAppCommand("resetinput", NULL);
    TextureDatabaseRuntime *menuDB = TextureDatabaseRuntime::GetDatabase("menu");
    TextureDatabaseRuntime::UpdateStreaming(0.01f, true);
    TextureDatabaseRuntime::Register(menuDB);
    bgTex = GetTexture("menu_bgmap");
    sliderEmpty = GetTexture("menu_sliderempty");
    sliderFull = GetTexture("menu_sliderfull");
    sliderNub = GetTexture("menu_slidernub");
    controlsBack = GetTexture("menu_adjback");
    controlsBack2 = GetTexture("menu_adjback2");
    CTimer::StartUserPause();
    for (int i = 0; i < 4; i++)
    {
        int coord1, coord2;
        LIB_PointerGetCoordinates(i, &coord1, &coord2, NULL);
        pointerCoords[i] = ScreenToMenu(CVector2D(coord1, coord2));
    }
}

void MobileMenu::Unload()
{
    TextureDatabaseRuntime *menuDB = TextureDatabaseRuntime::GetDatabase("menu");
    TextureDatabaseRuntime::Unregister(menuDB);
    DestroyTexture(bgTex);
    DestroyTexture(sliderEmpty);
    DestroyTexture(sliderFull);
    DestroyTexture(sliderNub);
    DestroyTexture(controlsBack);
    DestroyTexture(controlsBack2);
    TextureDatabaseRuntime::UpdateStreaming(0.01f, true);
    CTimer::EndUserPause();
}

void MobileMenu::InitForTitle()
{
    InitializedForSignOut = false;
    Load();
    AddScreen(new MainMenuScreen(false), false);
}

void MobileMenu::InitForDownload()
{
    InitializedForSignOut = false;
    Load();
    AddScreen(new DownloadScreen(), false);
}

void MobileMenu::UpdateDownload(int percent, bool done)
{
    if (pendingScreen)
        return;
    if (done)
    {
        RemoveTopScreen(false, true);
        AddScreen(new MainMenuScreen(false), true);
    }
    else
        ((DownloadScreen *)screenStack[0])->SetPercentage(percent);
}

void MobileMenu::InitForSignedOut()
{
    InitializedForSignOut = true;
    AllowMissionReplay = 0;
    while (screenStack.n() != 0)
        delete screenStack.Pop();
    if (CCutsceneMgr::IsCutsceneProcessing())
    {
        CCutsceneMgr::SkipCutscene();
        CCutsceneMgr::DeleteCutsceneData();
    }
    CTimer::EndUserPause();
    Load();
    AddScreen(new MainMenuScreen(false), false);
}

void MobileMenu::InitForPause()
{
    InitializedForSignOut = false;
    AudioEngine.ReportFrontendAudioEvent(AUDIO_EVENT_FRONTEND_START, 0.0f, 1.0f);
    AudioEngine.Service();
    Menu_SwitchOnFromGame();
    Menu_MapInitPause();
    Load();
    AddScreen(new MainMenuScreen(true), false);
    if (CWidget *pWidgetRadar = CTouchInterface::GetWidget(CTouchInterface::WIDGET_RADAR))
    {
        bool bCanUseRadarTap = true;
        if (CEntryExitManager::GetEnterState() == EE_ENTERING || CEntryExitManager::GetEnterState() == EE_CAMERA_FADE)
            bCanUseRadarTap = false;
        bool bEnteredThroughMapClick = pWidgetRadar->GetTapHoldTime() > 0.66f;
        if (bCanUseRadarTap && bEnteredThroughMapClick)
        {
            isMapMode = true;
            pendingScreen->opacity = 1.0f;
        }
    }
}

void MobileMenu::InitForSave()
{
    InitializedForSignOut = false;
    Load();
    AddScreen(new SaveScreen(), false);
}

void Menu_RetryMissionWrapped(void *data)
{
    Menu_DrawLoadScreen(false, 30);
    Menu_RetryMission();
}

void Menu_DontRetryMission(void *data)
{
    AllowMissionReplay = 0;
}

void MobileMenu::InitForRetry()
{
    InitializedForSignOut = false;
    Load();
    AddScreen(new YesNoScreen("FESZ_MF", "FESZ_RM", Menu_RetryMissionWrapped, NULL, Menu_DontRetryMission, false),
              false);
}

void Menu_LoadFailedOK(void *data)
{
    gMobileMenu.InitForSignedOut();
}

void MobileMenu::LoadFailed()
{
    InitializedForSignOut = false;
    Load();
    OkScreen *scr = new OkScreen("FET_LG", "FES_LCE", Menu_LoadFailedOK, NULL);
    scr->hasBack = false;
    AddScreen(scr, false);
}

void Menu_SaveFailedOK(void *data)
{
}

void MobileMenu::SaveFailed()
{
    InitializedForSignOut = false;
    Load();
    AddScreen(new OkScreen("FES_SVF", "FES_CMP", Menu_SaveFailedOK, NULL), false);
}

void Menu_RateGame(void *data)
{
    if (CLocalisation::GermanGame())
        OS_ServiceRateApp("com.rockstargames.gtasager");
    else
        OS_ServiceRateApp("com.rockstargames.gtasa");
}

void MobileMenu::InitForNag()
{
    InitializedForSignOut = false;
    if (!AllowNagScreen())
        return;
    Load();
    AddScreen(new YesNoScreen("FEH_RTE", "SA_RATE", Menu_RateGame, NULL, NULL, false), false);
}

void MobileMenu::Exit()
{
    Unload();
    isMapMode = false;
    pendingScreen = NULL;
    while (screenStack.n() != 0)
        delete screenStack.Pop();
    Menu_SwitchOffToGame();
    if (Menu_IsPlayingGame(true))
        skipFrame = 2;
}

void MobileMenu::PrepareToRender()
{
    CFont::SetAlphaFade(255.0f);
    CSprite2d::InitPerFrame();
    CFont::InitPerFrame();
    CFont::SetBackground(false, false);
    CFont::SetWrapx(RsGlobal.screenWidth);
    CFont::SetOrientation(FO_LEFT);
    CFont::SetCentreSize(RsGlobal.screenWidth);
    CFont::SetProportional(true);
    DefinedState2d();
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)rwBLENDINVSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, (void *)rwFILTERLINEAR);
    RwRenderStateSet(rwRENDERSTATETEXTUREADDRESS, (void *)rwTEXTUREADDRESSCLAMP);
}

RwIm2DVertex maVertices[4];

void SetVert(int i, float x, float y, float u, float v, const CRGBA &color)
{
    maVertices[i].x = x;
    maVertices[i].y = y;
    maVertices[i].z = 1.0f;
    maVertices[i].rhw = 1.0f;
    maVertices[i].s = u;
    maVertices[i].t = v;
    maVertices[i].r = color.red;
    maVertices[i].g = color.green;
    maVertices[i].b = color.blue;
    maVertices[i].a = color.alpha;
}

void MobileMenu::DrawQuad(CVector2D ul, CVector2D lr, CRGBA *col)
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, NULL);
    SetVert(0, ul.x, ul.y, 0.0f, 0.0f, col[0]);
    SetVert(1, lr.x, ul.y, 1.0f, 0.0f, col[1]);
    SetVert(2, ul.x, lr.y, 0.0f, 1.0f, col[2]);
    SetVert(3, lr.x, lr.y, 1.0f, 1.0f, col[3]);
    RwIm2DRenderPrimitive_BUGFIX(rwPRIMTYPETRISTRIP, maVertices, 4);
}

void MobileMenu::DrawQuad(CVector2D *coords, CRGBA *col)
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, NULL);
    SetVert(0, coords[0].x, coords[0].y, 0.0f, 0.0f, col[0]);
    SetVert(1, coords[1].x, coords[1].y, 0.0f, 0.0f, col[1]);
    SetVert(2, coords[2].x, coords[2].y, 0.0f, 0.0f, col[2]);
    SetVert(3, coords[3].x, coords[3].y, 0.0f, 0.0f, col[3]);
    RwIm2DRenderPrimitive_BUGFIX(rwPRIMTYPETRISTRIP, maVertices, 4);
}

void MobileMenu::DrawSprite(RwTexture *texture, CVector2D *coords, CVector2D *uvs, CRGBA *col)
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RwTextureGetRaster(texture));
    for (int i = 0; i < 4; i++)
        SetVert(i, coords[i].x, coords[i].y, uvs[i].x, uvs[i].y, col[i]);
    RwIm2DRenderPrimitive_BUGFIX(rwPRIMTYPETRISTRIP, maVertices, 4);
}

void MobileMenu::DrawSprite(RwTexture *texture, CRGBA col, CVector2D ul, CVector2D lr, CVector2D uv1, CVector2D uv2)
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RwTextureGetRaster(texture));
    SetVert(0, ul.x, ul.y, uv1.x, uv1.y, col);
    SetVert(1, lr.x, ul.y, uv2.x, uv1.y, col);
    SetVert(2, ul.x, lr.y, uv1.x, uv2.y, col);
    SetVert(3, lr.x, lr.y, uv2.x, uv2.y, col);
    RwIm2DRenderPrimitive_BUGFIX(rwPRIMTYPETRISTRIP, maVertices, 4);
}

void MobileMenu::DrawSprite(RwTexture *texture, CRGBA col, CVector2D ul, CVector2D lr)
{
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RwTextureGetRaster(texture));
    SetVert(0, ul.x, ul.y, 0.0f, 0.0f, col);
    SetVert(1, lr.x, ul.y, 1.0f, 0.0f, col);
    SetVert(2, ul.x, lr.y, 0.0f, 1.0f, col);
    SetVert(3, lr.x, lr.y, 1.0f, 1.0f, col);
    RwIm2DRenderPrimitive_BUGFIX(rwPRIMTYPETRISTRIP, maVertices, 4);
}
