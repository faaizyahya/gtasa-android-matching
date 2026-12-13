#include "../Core/dma.h"
#include "win.h"
#include "GameState.h"
#include "../Core/General.h"
#include "../Core/Pad.h"
#include "../Core/Timer.h"
#include "../Core/controllerconfig.h"
#include "../Core/player.h"
#include "../Maths/matrix.h"
#include "../Maths/Vector.h"
#include "../Animation/CutsceneMgr.h"
#include "../Audio/AEAudioHardware.h"
#include "../Control/script.h"
#include "../FrontEnd/Frontend.h"
#include "../FrontEnd/MobileMenu.h"
#include "../FrontEnd/MobileSettings.h"
#include "../FrontEnd/TouchInterface.h"
#include "../FrontEnd/CloudSaves.h"
#include "../RwStuff/MemoryMgr.h"
#include "../RwStuff/setup.h"
#include "../Text/text.h"
#include "../skeleton/skeleton.h"
#include "../../OSWrapper/OS_BASE/OS/OSEvent.h"
#include "../../OSWrapper/OS_BASE/OS/OSGamepad.h"
#include "../../OSWrapper/OS_BASE/OS/OSLanguage.h"
#include "../../OSWrapper/OS_BASE/OS/OSThread.h"
#include "../../RWMBR/SDK/rq/RenderQueue.h"
#include "../../RWMBR/SDK/src/bacamera.h"
#include "../../RWMBR/SDK/src/baimage.h"
#include "../../RWMBR/SDK/src/plcore/badebug.h"
#include "../../RWMBR/SDK/src/plcore/badevice.h"
#include "../../RWMBR/SDK/src/plcore/bamemory.h"
#include "../../RWMBR/SDK/src/plcore/rwstring.h"

// defined in OS_AND (no header of theirs is known; the return types are the DWARF's: OS_GamepadIsConnected and
// OS_SystemCheckPause return bool, which arm64's code shows where armv7's doesn't)
OSLanguageCode OS_LanguageUserSelected();
bool OS_ServiceAppCommand(const char *cmd, const char *args);
void OS_ScreenSetResolution(unsigned int width, unsigned int height);
bool OS_SystemCheckPause(int sleepTime);
void OS_ThreadMakeCurrent();
void OS_ThreadUnmakeCurrent();
bool OS_ThreadIsRunning(OSThreadHandle thread);
void OS_ThreadWait(OSThreadHandle untilFinished);
void OS_ThreadSleep(int uS);
unsigned int OS_TimeMS();
double OS_TimeAccurate();
bool OS_GamepadIsConnected(unsigned int padId, OSGamepadType *setType);
bool OS_GamepadButton(unsigned int padId, unsigned int buttonId);
float OS_GamepadAxis(unsigned int padId, unsigned int axisId);
void LIB_InputUpdate(int fromApp);
int LIB_PointerGetCoordinates(int deviceIndex, int *x, int *y, float *force);
extern "C" int mpg123_init();
extern "C" void mpg123_exit();

// defined elsewhere in the game (no header of theirs is known)
extern bool AnisoAvailable;
#if !defined(INDOROLEPLAY_STANDALONE)
extern void (*EnterGameFromSCFunc)();
#endif
void Menu_LoadSettings();
void LoadTelemetry();
void InitProfileData();
void EnterGameFromSC();
void updateUsage(bool background);
void DoGameState();
bool DoGameRestart();
bool SaveGameForPause(eSaveTypes state, char *Scriptname);

int WaitForApplicationInit;

bool ForceGermanBuild;
int IsGermanVersion = -1;

bool DoLowMemoryCleanup;

bool SkipPauseSave;

int PC_Scratch[16384];

bool bSuppressPrintfs;

RwBool startupDeactivate;

uint32 gGameState;
RwBool defaultFullscreenRes = TRUE;

CJoySticks AllValidWinJoys;

RwInt32 gNumVidModes = -1;

bool bPendingPause;

RwBool RwInitialized;

RwBool WasForegroundApp;
static RwSubSystemInfo GsubSysInfo[16];

RwInt32 GcurSel, GcurSelVM = -1;

RwV2d leftStickPos[2], rightStickPos[2];

psGlobalType PsGlobal;

OSGamepadType GamepadType = (OSGamepadType)-1;
bool hackNextTick;
bool lastEnterWasTouch;

CVector MarketingCamBaseOffset;
CMatrix MarketingCamBaseRotation;
CVector MarketingCamOffset;
CVector MarketingCamRotation;

bool PlayerDrivingCar()
{
    return false;
}

bool IsCarTurret()
{
    return false;
}

CJoySticks::CJoySticks()
{
    for (int JoyNumber = 0; JoyNumber < NUM_OF_GAME_JOYS; JoyNumber++)
    {
        ClearJoyInfo(JoyNumber);
    }
}

void CJoySticks::ClearJoyInfo(int JoyNumber)
{
    JoyStickNum[JoyNumber].wDeviceID = 0;
    JoyStickNum[JoyNumber].bJoyAttachedToPort = false;
    JoyStickNum[JoyNumber].bZAxisPresent = false;
    JoyStickNum[JoyNumber].bZRotPresent = false;
}

void psErrorMessage(const RwChar *message)
{
}

void psWarningMessage(const RwChar *message)
{
}

RwBool psCameraBeginUpdate(RwCamera *pCamera)
{
    if (!RwCameraBeginUpdate(Scene.camera))
    {
        RsEventHandler(rsACTIVATE, (void *)FALSE);

        return FALSE;
    }

    return TRUE;
}

void psCameraShowRaster(RwCamera *camera)
{
    RwCameraShowRaster(camera, NULL, 0);
}

RwUInt32 psTimer()
{
    return OS_TimeMS();
}

RwImage *psGrabScreen(RwCamera *camera)
{
    return NULL;
}

void psMouseSetVisibility(RwBool visible)
{
}

RwChar *psPathnameCreate(const RwChar *srcBuffer)
{
    RwChar *dstBuffer;
    RwChar *charToConvert;

    dstBuffer = (RwChar *)CMemoryMgr::Malloc(rwstrlen(srcBuffer) + 1);

    if (dstBuffer)
    {
        rwstrcpy(dstBuffer, srcBuffer);

        while ((charToConvert = rwstrchr(dstBuffer, '/')))
        {
            *charToConvert = '\\';
        }
    }

    return dstBuffer;
}

void psPathnameDestroy(RwChar *buffer)
{
    if (buffer)
    {
        RwFree(buffer);
    }
}

RwChar psPathGetSeparator()
{
    return '\\';
}

RwMemoryFunctions *psGetMemoryFunctions()
{
    static RwMemoryFunctions memFuncs = {CMemoryMgr::Malloc, CMemoryMgr::Free, CMemoryMgr::Realloc, CMemoryMgr::Calloc};

    return &memFuncs;
}

RwBool psInstallFileSystem()
{
    return TRUE;
}

RwBool psNativeTextureSupport()
{
    return TRUE;
}

void psDebugMessageHandler(RwDebugType type, const RwChar *str)
{
}

void InitialiseLanguage();

RwBool psInitialize()
{
    PsGlobal.lastMousePos.x = PsGlobal.lastMousePos.y = 0.0f;
    PsGlobal.fullScreen = FALSE;

    RsGlobal.ps = &PsGlobal;

    InitialiseLanguage();

    gGameState = GS_START_UP;

    Menu_LoadSettings();
    LoadTelemetry();
    InitProfileData();

#if !defined(INDOROLEPLAY_STANDALONE)
    EnterGameFromSCFunc = EnterGameFromSC;
#endif

    TheText.Unload(false);

    return TRUE;
}

void psTerminate()
{
}

RwBool psAlwaysOnTop(RwBool alwaysOnTop)
{
    return FALSE;
}

bool IsForegroundApp()
{
    return true;
}

bool WasForegroundAppLastFrame()
{
    return WasForegroundApp;
}

bool HasAppJustRegainedForeground()
{
    return IsForegroundApp() && !WasForegroundAppLastFrame();
}

int32 GetBestRefreshRate(uint32 width, uint32 height, uint32 depth)
{
    return 60;
}

const char *GetVideoCardName()
{
    return GsubSysInfo[GcurSel].name;
}

RwBool psSelectDevice()
{
    return TRUE;
}

void InitialiseLanguage()
{
    OSLanguageCode userLanguage = OS_LanguageUserSelected();

    if (ForceGermanBuild)
    {
        userLanguage = OSLC_German;
    }

    switch (userLanguage)
    {
    case OSLC_French_Canada:
    case OSLC_French_France:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_FRENCH;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_FRENCH;
        break;

    case OSLC_Spanish_LatAm:
    case OSLC_Spanish_Spain:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_SPANISH;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_SPANISH;
        break;

    case OSLC_German:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_GERMAN;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_GERMAN;
        break;

    default:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_ENGLISH;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_ENGLISH;
        break;

    case OSLC_Italian:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_ITALIAN;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_ITALIAN;
        break;

    case OSLC_Russian:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_RUSSIAN;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_RUSSIAN;
        break;

    case OSLC_Japanese:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_JAPANESE;
        FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_JAPANESE;
        break;
    }

    FrontEndMenuManager.OS_Language = userLanguage;

    MobileSettings::Set(MS_Language, FrontEndMenuManager.m_PrefsLanguage);

    TheText.Unload(false);
    TheText.Load(false);
}

void CheckAniso()
{
    AnisoAvailable = false;
}

void UpdateInput()
{
    LIB_InputUpdate(1);
}

bool bFirstTime = true;

unsigned int MainGameFunc(void *unused)
{
    RwV2d pos;
    RwInt32 argc, i;
    RwChar **argv;
    RwBool padOK = TRUE;  // unused
    RwBool initMPEGFlag;

    u_native seed = (u_native)(OS_TimeAccurate() * 1234234234.0);
    if (unused)
    {
        seed += (u_native)&unused;
    }
    CGeneral::SetRandomSeed(seed);

    {
        RwRect r;

        r.x = r.y = 0;
        r.w = RsGlobal.screenWidth;
        r.h = RsGlobal.screenHeight;

        RsEventHandler(rsCAMERASIZE, &r);
    }

    do
    {
        RwInitialized = TRUE;

        pos.x = RsGlobal.screenWidth * 0.5f;
        pos.y = RsGlobal.screenHeight * 0.5f;

        RsMouseSetPos(&pos);

        while (!RsGlobal.quit && !gMobileMenu.m_WantsToRestartGame)
        {
            static double lastTime;
            double curTime = OS_TimeAccurate();
            float delta = curTime - lastTime;
            lastTime = curTime;

            if (OS_SystemCheckPause(10) == TRUE)
            {
                updateUsage(false);
                OS_SystemCheckPause(-1);
                updateUsage(true);
            }
            else
            {
                static unsigned int lastUsageTime;
                unsigned int curUsageTime = OS_TimeMS();

                if (curUsageTime - lastUsageTime > 30000)
                {
                    updateUsage(false);
                    lastUsageTime = curUsageTime;
                }
            }

            if (gGameState != GS_PLAYING_GAME)
            {
                UpdateInput();
            }

            LIB_PointerGetCoordinates(0, &FrontEndMenuManager.WinMousePosX, &FrontEndMenuManager.WinMousePosY, NULL);

            DoGameState();

            SCCloudSaveStateUpdate();
        }
    } while (DoGameRestart());

    RsEventHandler(rsRWTERMINATE, NULL);

    RsEventHandler(rsTERMINATE, NULL);

    renderQueue->Flush();
    RenderQueue::Kill();

    CMemoryMgr::Shutdown();

    return 0;
}

int GetMobileEffectSetting()
{
    return FrontEndMenuManager.m_PrefsMobileEffects;
}

OSThreadHandle mainThread;

bool OS_ApplicationInitialize(int argc, const char **argv)
{
    if (argc > 1)
    {
        OS_ScreenSetResolution(1280, 720);
    }

    ForceGermanBuild = OS_ServiceAppCommand("ForceGermanBuild", "");

    return true;
}

bool OS_ApplicationStartup(int width, int height, int argc, const char **argv)
{
    mpg123_init();

    if (RsEventHandler(rsINITIALIZE, NULL) == rsEVENTERROR)
    {
        return false;
    }

    ControlsManager.MakeControllerActionsBlank();
    ControlsManager.InitDefaultControlConfiguration();
    ControlsManager.InitDefaultControlConfigMouse(MousePointerStateHelper.GetMouseSetUp(),
                                                  !FrontEndMenuManager.m_ControlMethod);
    ControlsManager.InitDefaultControlConfigJoyPad(32);

    OS_ThreadMakeCurrent();

    RenderQueue::Initialize();

    WaitForApplicationInit = TRUE;

    renderQueue->QueueCommand(rqInit);
    renderQueue->ApplyQueued();

    renderQueue->Flush();

    MobileSettings::SetRendererDefaults();

    if (RsEventHandler(rsRWINITIALIZE, NULL) == rsEVENTERROR)
    {
        RsEventHandler(rsTERMINATE, NULL);

        return false;
    }

    return true;
}

bool OS_ApplicationTick(float delta)
{
    if (!mainThread)
    {
        OS_ThreadUnmakeCurrent();

        mainThread = OS_ThreadLaunch(MainGameFunc, NULL, 1, "MainThread", 1, OSTP_HIGH);

        while (!OS_ThreadIsRunning(mainThread))
        {
            OS_ThreadSleep(1000);
        }

        return true;
    }

    if (!OS_ThreadIsRunning(mainThread))
    {
        OS_ThreadClose(mainThread);

        mpg123_exit();

        return false;
    }

    OS_ThreadSleep(5000);

    return true;
}

void OS_ApplicationEvent(OSEventType type, void *data)
{
    switch (type)
    {
    case OSET_RequestExit:
    {
        RsGlobal.quit = TRUE;

        OS_ThreadWait(mainThread);

        break;
    }

    case OSET_Pause:
    {
        SaveGameForPause(eExitSave, NULL);

        CTimer::StartUserPause();

        if (!CPad::GetPad(0)->DisablePlayerControls && !CCutsceneMgr::IsCutsceneRunning() &&
            !CCutsceneMgr::IntroTextIsActiveHack && !gMobileMenu.IsActive() &&
            !CTouchInterface::AnyWidgetsUsingAltBack() && FindPlayerPed(-1))
        {
            bPendingPause = true;
        }

        AEAudioHardware.PauseOpenAL(1);

        break;
    }

    case OSET_Resume:
    {
        OS_ThreadUnmakeCurrent();

        CTimer::Update();

        if (!gMobileMenu.IsActive())
        {
            CTimer::EndUserPause();
        }

        AEAudioHardware.PauseOpenAL(0);

        break;
    }

    case OSET_LowMemory:
    {
        DoLowMemoryCleanup = true;

        break;
    }
    }
}

bool DoesPadHaveInput(int padID)
{
    if (OS_GamepadIsConnected(padID, NULL) == TRUE)
    {
        for (int but = 0; but < 13; but++)
        {
            if (OS_GamepadButton(padID, but))
            {
                return true;
            }
        }

        for (int i = 0; i < 6; i++)
        {
            float val = fabsf(OS_GamepadAxis(padID, i + OSX360_AXIS_X1));

            if (val > 0.4f)
            {
                return true;
            }
        }
    }

    return false;
}

bool MarketingControllerEnabled;
bool MarketingToggleMission;
bool MarketingToggleBackZone;
bool MarketingToggleForwardZone;
bool MarketingScreenshot;
bool MarketingCheatsOff;
bool MarketingDebugCamera;

int CapturePad(unsigned int padID)
{
    OSGamepadType type = OSGT_Generic;

    if (ControlsManager.m_bJoyJustInitialised)
    {
        ControlsManager.m_OldJoyState = 0;
        ControlsManager.m_NewJoyState = 0;
        ControlsManager.m_bJoyJustInitialised = false;
    }
    else
    {
        ControlsManager.m_OldJoyState = ControlsManager.m_NewJoyState;
    }

    if (OS_GamepadIsConnected(padID, &type) == TRUE)
    {
        if (!MarketingControllerEnabled)
        {
            // The OS wrapper's numbering (OSGamepad.h): the second pad's buttons in the Xperia Play's names, the
            // others' in the Xbox 360's (the original's DWARF has both enums; which branch used which is unconfirmed).
            // m_NewJoyState gets bit N - 1 for the controller config's joystick button N (eJOY_BUTTONS)
            leftStickPos[padID].x = OS_GamepadAxis(padID, OSX360_AXIS_X1);
            leftStickPos[padID].y = OS_GamepadAxis(padID, OSX360_AXIS_Y1);
            rightStickPos[padID].x = OS_GamepadAxis(padID, OSX360_AXIS_X2);
            rightStickPos[padID].y = OS_GamepadAxis(padID, OSX360_AXIS_Y2);

            GamepadType = type;

            int &joyState = ControlsManager.m_NewJoyState;
            joyState = 0;

            if (padID == 1)
            {
                joyState |= OS_GamepadButton(padID, OSXP_X) ? 2 : 0;
                joyState |= OS_GamepadButton(padID, OSXP_SQ) ? 4 : 0;
                joyState |= OS_GamepadButton(padID, OSXP_TRI) ? 8 : 0;
                joyState |= OS_GamepadButton(padID, OSXP_O);

                joyState |= OS_GamepadButton(padID, OSXP_R1) ? 0x20 : 0;
                joyState |= OS_GamepadButton(padID, OSXP_L1) ? 0x10 : 0;
            }
            else
            {
                joyState |= OS_GamepadButton(padID, OSX360_B);
                joyState |= OS_GamepadButton(padID, OSX360_A) ? 2 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_X) ? 4 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_Y) ? 8 : 0;

                bool L1State = OS_GamepadButton(padID, OSX360_L1);
                bool R1State = OS_GamepadButton(padID, OSX360_R1);
                joyState |= L1State ? 0x10 : 0;
                joyState |= R1State ? 0x20 : 0;

                bool L2State = OS_GamepadAxis(padID, OSX360_AXIS_L2) > 0.75f;
                bool R2State = OS_GamepadAxis(padID, OSX360_AXIS_R2) > 0.75f;
                joyState |= L2State ? 0x40 : 0;
                joyState |= R2State ? 0x80 : 0;

                joyState |= OS_GamepadButton(padID, OSX360_BACK) ? 0x100 : 0;

                joyState |= OS_GamepadButton(padID, OSX360_L3) ? 0x200 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_R3) ? 0x400 : 0;

                joyState |= OS_GamepadButton(padID, OSX360_DPADUP) ? 0x1000 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_DPADRIGHT) ? 0x2000 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_DPADDOWN) ? 0x4000 : 0;
                joyState |= OS_GamepadButton(padID, OSX360_DPADLEFT) ? 0x8000 : 0;
            }
        }
    }
    else
    {
        GamepadType = (OSGamepadType)-1;

        int &joyState = ControlsManager.m_NewJoyState;
        joyState = 0;
    }

    if (hackNextTick)
    {
        int &joyState = ControlsManager.m_NewJoyState;
        joyState |= 1;
        hackNextTick = false;
    }

    RsPadEventHandler(rsPADBUTTONUP, &padID);

    if (CPad::GetMapPadOneToPadTwo())
    {
        padID = 1;
    }

    RsPadEventHandler(rsPADBUTTONUP, &padID);
    RsPadEventHandler(rsPADBUTTONDOWN, &padID);

    CPad *pPad;

    if (CPad::GetMapPadOneToPadTwo())
    {
        padID = 1;
    }

    pPad = CPad::GetPad(padID);

    {
        float deadzone = (type == OSGT_Xbox360) ? 0.3f : 0.05f;

        if (fabs(leftStickPos[padID].x) > deadzone)
            pPad->PCTempJoyState.LeftStickX = leftStickPos[padID].x * 128.0f;
        if (fabs(leftStickPos[padID].y) > deadzone)
            pPad->PCTempJoyState.LeftStickY = leftStickPos[padID].y * 128.0f;
        if (fabs(rightStickPos[padID].x) > deadzone)
            pPad->PCTempJoyState.RightStickX = rightStickPos[padID].x * 128.0f;
        if (fabs(rightStickPos[padID].y) > deadzone)
            pPad->PCTempJoyState.RightStickY = rightStickPos[padID].y * -128.0f;
    }

    return 1;
}
