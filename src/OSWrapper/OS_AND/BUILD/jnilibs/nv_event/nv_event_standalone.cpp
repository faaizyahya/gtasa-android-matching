// OSWrapper/OS_AND/BUILD/jnilibs/nv_event/nv_event.cpp: part of the Code/Android/OSWrapperInt.cpp unity build (see its first comment).
// Uses from files earlier in the unity build: TouchSense::deleteInstance (TouchSenseImm.cpp), AND_KeyboardSoftClosed
// (ANDKeyboard.cpp), IsAndroidPaused (ANDMain.cpp), OS_ApplicationEvent.
#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_event/nv_event.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_thread/nv_thread.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_util/nv_util.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/war_billing/war_billing.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/war_gamepad/war_gamepad.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/war_media/war_media.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/war_utils/war_http.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_standalone.h"
#include "OSWrapper/OS_BASE/OS/OSEvent.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/immersion/TouchSenseImm.h"

// Android's MotionEvent ACTION_POINTER_UP and ACTION_POINTER_2_UP, which the multitouch handler compares the action
// with (names after Android's, not the original's (unconfirmed))
#define NV_ACTION_POINTER_UP 6
#define NV_ACTION_POINTER_2_UP 0x106

// defined in OS_AND/ANDKeyboard.cpp and OS_AND/ANDMain.cpp, earlier in the unity build (they have no headers of
// their own)
void WarKeyboardInit(JNIEnv *env);
void AND_KeyboardSoftClosed();
extern int IsAndroidPaused;  // defined in ANDMain.cpp

#define MODULE "NVEvent"

#define NV_EVENT_QUEUE_ELEMENTS 256
#define NV_EVENT_QUEUE_MASK (NV_EVENT_QUEUE_ELEMENTS - 1)

bool DoInitGraphics;

struct NVEventSync
{
    pthread_cond_t m_cond;
    bool m_block;
};

typedef struct NVEventSync NVEventSem;

typedef struct NVEventQueue
{
    int32_t m_nextInsertIndex;
    int32_t m_headIndex;
    pthread_mutex_t m_mutex;
    NVEventSync m_nativeSync;
    NVEventSync m_javaSync;
    const int *m_waitEventTypes;
    int m_waitEventTypeCount;
    bool m_processingPause;
    NVEvent m_events[NV_EVENT_QUEUE_ELEMENTS];
} NVEventQueue;

inline bool isSacred(NVEventType type)
{
    switch (type)
    {
    case NV_EVENT_WINDOW_SIZE:
    case NV_EVENT_QUIT:
    case NV_EVENT_PAUSE:
    case NV_EVENT_RESUME:
        return true;
    default:
        return false;
    }
}

static NVKeyCode s_keyMapping[256];
bool capsLockOn;
static NVEventQueue s_eventQueue;
static jobject s_event_globalThiz = NULL;
static jmethodID s_initEGL = NULL;
static jmethodID s_swap = NULL;
static jmethodID s_makeCurrent = NULL;
static jmethodID s_unMakeCurrent = NULL;
static jmethodID s_finish = NULL;
static jmethodID s_loadFile = NULL;
static jfieldID s_event_lengthId = NULL;
static jfieldID s_event_dataId = NULL;
static jmethodID s_loadTexture = NULL;
static jfieldID s_widthId = NULL;
static jfieldID s_heightId = NULL;
static jfieldID s_texDataId = NULL;
static jmethodID s_getOri = NULL;
static pthread_t s_mainThread;
static bool s_alreadyFinishing = false;
static bool s_supportPauseResume = true;

static void unlockAll(NVEventSem *sem)
{
    sem->m_block = false;
    pthread_cond_broadcast(&sem->m_cond);
}

static int32_t wait(NVEventSem *sem, pthread_mutex_t *mutex, int waitMS)
{
    if (sem->m_block)
    {
        if (waitMS < 0)
        {
            return pthread_cond_wait(&sem->m_cond, mutex);
        }
        else
        {
            // original bug: pthread_cond_timedwait takes an absolute time, and 5 s after the epoch has long passed, so
            // this returns at once (and waitMS * 1000 is microseconds in the nanoseconds)
            struct timespec timeToWait;
            timeToWait.tv_sec = 5;
            timeToWait.tv_nsec = waitMS * 1000;
            return pthread_cond_timedwait(&sem->m_cond, mutex, &timeToWait);
        }
    }
    return 0;
}

static void signal(NVEventSem *sem)
{
    pthread_cond_signal(&sem->m_cond);
}

static void syncInit(NVEventSync *sync)
{
    pthread_cond_init(&sync->m_cond, NULL);
    sync->m_block = true;
}

static void syncDestroy(NVEventSync *sync)
{
    pthread_cond_destroy(&sync->m_cond);
}

static void AddKeyMapping(JNIEnv *env, jobject thiz, jclass KeyCode_class, const char *name, NVKeyCode value)
{
    jfieldID id = env->GetStaticFieldID(KeyCode_class, name, "I");
    // the missing-field test comes first (209:6, ExceptionClear at 210)
    if (!id)
    {
        env->ExceptionClear();
    }
    else
    {
        int keyID = env->GetStaticIntField(KeyCode_class, id);
        if (keyID < 256)
            s_keyMapping[keyID] = value;
    }
}

static void initMap(JNIEnv *env, jobject thiz)
{
    jclass KeyCode_class = env->FindClass("android/view/KeyEvent");
    memset(s_keyMapping, 0, sizeof(s_keyMapping));
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_BACK", NV_KEYCODE_BACK);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_TAB", NV_KEYCODE_TAB);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_ENTER", NV_KEYCODE_ENTER);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_MENU", NV_KEYCODE_MENU);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_SPACE", NV_KEYCODE_SPACE);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_ENDCALL", NV_KEYCODE_ENDCALL);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_HOME", NV_KEYCODE_HOME);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DPAD_LEFT", NV_KEYCODE_DPAD_LEFT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DPAD_UP", NV_KEYCODE_DPAD_UP);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DPAD_RIGHT", NV_KEYCODE_DPAD_RIGHT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DPAD_DOWN", NV_KEYCODE_DPAD_DOWN);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DPAD_CENTER", NV_KEYCODE_ENTER);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_DEL", NV_KEYCODE_DEL);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_0", NV_KEYCODE_0);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_1", NV_KEYCODE_1);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_2", NV_KEYCODE_2);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_3", NV_KEYCODE_3);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_4", NV_KEYCODE_4);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_5", NV_KEYCODE_5);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_6", NV_KEYCODE_6);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_7", NV_KEYCODE_7);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_8", NV_KEYCODE_8);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_9", NV_KEYCODE_9);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_A", NV_KEYCODE_A);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_B", NV_KEYCODE_B);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_C", NV_KEYCODE_C);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_D", NV_KEYCODE_D);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_E", NV_KEYCODE_E);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_F", NV_KEYCODE_F);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_G", NV_KEYCODE_G);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_H", NV_KEYCODE_H);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_I", NV_KEYCODE_I);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_J", NV_KEYCODE_J);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_K", NV_KEYCODE_K);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_L", NV_KEYCODE_L);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_M", NV_KEYCODE_M);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_N", NV_KEYCODE_N);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_O", NV_KEYCODE_O);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_P", NV_KEYCODE_P);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_Q", NV_KEYCODE_Q);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_R", NV_KEYCODE_R);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_S", NV_KEYCODE_S);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_T", NV_KEYCODE_T);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_U", NV_KEYCODE_U);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_V", NV_KEYCODE_V);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_W", NV_KEYCODE_W);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_X", NV_KEYCODE_X);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_Y", NV_KEYCODE_Y);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_Z", NV_KEYCODE_Z);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_STAR", NV_KEYCODE_STAR);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_PLUS", NV_KEYCODE_PLUS);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_MINUS", NV_KEYCODE_MINUS);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_NUM", NV_KEYCODE_NUM);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_ALT_LEFT", NV_KEYCODE_ALT_LEFT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_ALT_RIGHT", NV_KEYCODE_ALT_RIGHT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_SHIFT_LEFT", NV_KEYCODE_SHIFT_LEFT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_SHIFT_RIGHT", NV_KEYCODE_SHIFT_RIGHT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_APOSTROPHE", NV_KEYCODE_APOSTROPHE);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_SEMICOLON", NV_KEYCODE_SEMICOLON);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_EQUALS", NV_KEYCODE_EQUALS);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_COMMA", NV_KEYCODE_COMMA);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_PERIOD", NV_KEYCODE_PERIOD);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_SLASH", NV_KEYCODE_SLASH);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_GRAVE", NV_KEYCODE_GRAVE);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_LEFT_BRACKET", NV_KEYCODE_LEFT_BRACKET);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_BACKSLASH", NV_KEYCODE_BACKSLASH);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_RIGHT_BRACKET", NV_KEYCODE_RIGHT_BRACKET);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_CAPS_LOCK", NV_KEYCODE_CAPS_LOCK);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_AT", NV_KEYCODE_AT);
    AddKeyMapping(env, thiz, KeyCode_class, "KEYCODE_BACKSPACE", NV_KEYCODE_BACKSPACE);
}

const char *NVEventGetEventStr(NVEventType eventType)
{
    switch (eventType)
    {
    case NV_EVENT_KEY:
        return "NV_EVENT_KEY";
    case NV_EVENT_CHAR:
        return "NV_EVENT_CHAR";
    case NV_EVENT_TOUCH:
        return "NV_EVENT_TOUCH";
    case NV_EVENT_MULTITOUCH:
        return "NV_EVENT_MULTITOUCH";
    case NV_EVENT_ACCEL:
        return "NV_EVENT_ACCEL";
    case NV_EVENT_WINDOW_SIZE:
        return "NV_EVENT_WINDOW_SIZE";
    case NV_EVENT_QUIT:
        return "NV_EVENT_QUIT";
    case NV_EVENT_PAUSE:
        return "NV_EVENT_PAUSE";
    case NV_EVENT_RESUME:
        return "NV_EVENT_RESUME";
    case NV_EVENT_LOMEM:
        return "NV_EVENT_LOMEM";
    }
    return "unknown event type!";
}

int NVEventGetOrientation()
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    return env->CallIntMethod(s_event_globalThiz, s_getOri);
}

char *NVEventLoadFile(const char *file)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    jstring test = env->NewStringUTF(file);
    jobject rawData = env->CallObjectMethod(s_event_globalThiz, s_loadFile, test);
    jbyteArray data = (jbyteArray)env->GetObjectField(rawData, s_event_dataId);
    int size = env->GetIntField(rawData, s_event_lengthId);
    unsigned char *data2 = (unsigned char *)env->GetByteArrayElements(data, NULL);
    char *buffer = new char[size + 1];
    memcpy(buffer, data2, size);
    buffer[size] = '\0';
    env->ReleaseByteArrayElements(data, (jbyte *)data2, 0);
    env->DeleteLocalRef(rawData);
    return buffer;
}

void *NVEventGetTextureData(const char *filename, unsigned char *&pixels, unsigned int &width, unsigned int &height,
                            unsigned int &format, unsigned int &type)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    jstring test = env->NewStringUTF(filename);
    jobject rawTexture = env->CallObjectMethod(s_event_globalThiz, s_loadTexture, test);
    jbyteArray data = (jbyteArray)env->GetObjectField(rawTexture, s_texDataId);
    width = env->GetIntField(rawTexture, s_widthId);
    height = env->GetIntField(rawTexture, s_heightId);
    format = 0x1908;  // GL_RGBA
    type = 0x1401;  // GL_UNSIGNED_BYTE
    pixels = (unsigned char *)env->GetByteArrayElements(data, NULL);
    env->DeleteLocalRef(rawTexture);
    return data;
}

void NVEventReleaseTextureData(void *data, unsigned char *pixels)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    env->ReleaseByteArrayElements((jbyteArray)data, (jbyte *)pixels, JNI_ABORT);
    env->DeleteLocalRef((jobject)data);
}

static void NVEventInit(JNIEnv *env, jobject thiz)
{
    if (!s_event_globalThiz)
    {
        s_event_globalThiz = env->NewGlobalRef(thiz);
        if (!s_event_globalThiz)
            __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: Thiz NewGlobalRef failed!");
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Thiz NewGlobalRef: 0x%p", s_event_globalThiz);
    }

    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "initMap");
    initMap(env, thiz);

    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "file methods");
    jclass activity_class = env->FindClass("com/nvidia/devtech/NvEventQueueActivity");
    s_loadFile = env->GetMethodID(activity_class, "loadFile",
                                  "(Ljava/lang/String;)Lcom/nvidia/devtech/NvEventQueueActivity$RawData;");
    jclass RawData_class = env->FindClass("com/nvidia/devtech/NvEventQueueActivity$RawData");
    s_event_lengthId = env->GetFieldID(RawData_class, "length", "I");
    s_event_dataId = env->GetFieldID(RawData_class, "data", "[B");

    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "texture methods");
    s_loadTexture = env->GetMethodID(activity_class, "loadTexture",
                                     "(Ljava/lang/String;)Lcom/nvidia/devtech/NvEventQueueActivity$RawTexture;");
    jclass RawTexture_class = env->FindClass("com/nvidia/devtech/NvEventQueueActivity$RawTexture");
    s_widthId = env->GetFieldID(RawTexture_class, "width", "I");
    s_heightId = env->GetFieldID(RawTexture_class, "height", "I");
    s_texDataId = env->GetFieldID(RawTexture_class, "data", "[B");

    s_getOri = env->GetMethodID(activity_class, "getOrientation", "()I");

    NVEventQueue *q = &s_eventQueue;
    q->m_nextInsertIndex = 0;
    q->m_headIndex = 0;
    pthread_mutex_init(&q->m_mutex, NULL);
    syncInit(&q->m_nativeSync);
    syncInit(&q->m_javaSync);
    q->m_processingPause = false;
    q->m_waitEventTypeCount = 0;
    q->m_waitEventTypes = NULL;
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Leave NVEventInit");

    WarGamepadInit(env);
    WarBillingInit(env);
    WarKeyboardInit(env);
    WarHttpInit(env);
    AND_MovieInit(env);
}

static void NVEventShutdown()
{
    JNIEnv *jniEnv = NVThreadGetCurrentJNIEnv();
    if (!jniEnv || !s_event_globalThiz)
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: DestroyingRegisteredObjectInstance no TLS data!");

#if !defined(__aarch64__)
    TouchSense::deleteInstance();
#endif

    jniEnv->DeleteGlobalRef(s_event_globalThiz);
    s_event_globalThiz = NULL;
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Released global thiz!");

    NVEventQueue *q = &s_eventQueue;
    pthread_mutex_destroy(&q->m_mutex);
    unlockAll(&q->m_nativeSync);
    unlockAll(&q->m_javaSync);
    syncDestroy(&q->m_nativeSync);
    syncDestroy(&q->m_javaSync);
}

static bool isEventType(NVEventQueue *q, const NVEvent *event)
{
    for (int32_t i = 0; i < q->m_waitEventTypeCount; i++)
        if (event->m_type == q->m_waitEventTypes[i])
            return true;
    return false;
}

static bool scanForEvents(NVEventQueue *q)
{
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "scanForEvents");
    for (int32_t i = 0; i < q->m_waitEventTypeCount; i++)
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "    event %s",
                            NVEventGetEventStr((NVEventType)q->m_waitEventTypes[i]));

    for (int32_t i = q->m_headIndex; i != q->m_nextInsertIndex; i = (i + 1) & NV_EVENT_QUEUE_MASK)
    {
        const NVEvent *event = q->m_events + i;
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "examining event type [%d]: %s", i,
                            NVEventGetEventStr(event->m_type));
        if (isEventType(q, event))
        {
            __android_log_print(ANDROID_LOG_DEBUG, MODULE, "event matched");
            return true;
        }
    }
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "event not matched");
    return false;
}

static void insert(NVEventQueue *q, NVEvent *ev)
{
    int32_t nextNext = (q->m_nextInsertIndex + 1) & NV_EVENT_QUEUE_MASK;
    if (nextNext == q->m_headIndex)
    {
        // the queue is full: replace the oldest event that isn't sacred. The original advances from nextNext + 1
        // every time, so it spins forever if the first two events are sacred (NVIDIA's bug, kept: it's in the code)
        int32_t cur = nextNext;
        while (cur != q->m_nextInsertIndex && isSacred(q->m_events[cur].m_type))
            cur = (nextNext + 1) & NV_EVENT_QUEUE_MASK;
        if (cur != q->m_nextInsertIndex)
        {
            q->m_events[cur] = *ev;
            return;
        }
    }
    q->m_events[q->m_nextInsertIndex] = *ev;
    q->m_nextInsertIndex = nextNext;
}

static void NVEventFlushQueue(NVEventQueue *q)
{
    // TODO: unconfirmed shape (the original copies the first sacred event to the head and stops)
    pthread_mutex_lock(&q->m_mutex);
    int newNextInsertIndex = q->m_headIndex;
    for (int i = q->m_headIndex; i != q->m_nextInsertIndex; i = (i + 1) & NV_EVENT_QUEUE_MASK)
    {
        NVEvent *ev = q->m_events + i;
        if (isSacred(ev->m_type))
        {
            q->m_events[newNextInsertIndex] = *ev;
            break;
        }
    }
    pthread_mutex_unlock(&q->m_mutex);
}

// Queues an event from Java's thread and wakes the native side. A pause (unless NVEventWaitForEvents is waiting for
// other types) also blocks Java until the native side has handled it: NVEventRemoveOldest signals m_javaSync when it's
// next called after taking the pause
static void NVEventInsertNewest(NVEventQueue *q, NVEvent *ev)
{
    if (s_alreadyFinishing)
        return;
    pthread_mutex_lock(&q->m_mutex);
    if (q->m_waitEventTypes && !isEventType(q, ev))
    {
        insert(q, ev);
        pthread_mutex_unlock(&q->m_mutex);
    }
    else if (!q->m_waitEventTypes && ev->m_type == NV_EVENT_PAUSE)
    {
        insert(q, ev);
        signal(&q->m_nativeSync);
        wait(&q->m_javaSync, &q->m_mutex, -1);
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "java unblocking from native handling pause");
        pthread_mutex_unlock(&q->m_mutex);
    }
    else
    {
        insert(q, ev);
        signal(&q->m_nativeSync);
        pthread_mutex_unlock(&q->m_mutex);
    }
}

// The DWARF's local is retVal, declared at line 614 between the lock (613) and the pause test (615); declared after
// the pause block, NVEventGetNextEvent (which inlines this) had a cbz where the original has "cmp r0, #0; beq".
static int32_t NVEventRemoveOldest(NVEventQueue *q, NVEvent *ev, int waitMSecs)
{
    pthread_mutex_lock(&q->m_mutex);
    int retVal = false;
    if (q->m_processingPause)
    {
        q->m_processingPause = false;
        signal(&q->m_javaSync);
    }
    if (q->m_nextInsertIndex == q->m_headIndex)
    {
        if (waitMSecs == 0)
            goto out;
        wait(&q->m_nativeSync, &q->m_mutex, waitMSecs);
        if (q->m_nextInsertIndex == q->m_headIndex)
            goto out;
    }
    *ev = q->m_events[q->m_headIndex];
    if (ev->m_type == NV_EVENT_PAUSE)
        q->m_processingPause = true;
    q->m_headIndex = (q->m_headIndex + 1) & NV_EVENT_QUEUE_MASK;
    retVal = true;
out:
    pthread_mutex_unlock(&q->m_mutex);
    return retVal;
}

int32_t NVEventGetNextEvent(NVEvent *ev, int waitMSecs)
{
    return NVEventRemoveOldest(&s_eventQueue, ev, waitMSecs);
}

int32_t NVEventWaitForEvents(const int *eventTypes, int numEvents, int waitMSecs)
{
    int32_t ret = false;
    pthread_mutex_lock(&s_eventQueue.m_mutex);
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "entered NVEventWaitForEvents, wait time %d", waitMSecs);
    s_eventQueue.m_waitEventTypes = eventTypes;
    s_eventQueue.m_waitEventTypeCount = numEvents;
    if (scanForEvents(&s_eventQueue))
    {
        ret = true;
    }
    else
    {
        wait(&s_eventQueue.m_nativeSync, &s_eventQueue.m_mutex, waitMSecs);
        ret = scanForEvents(&s_eventQueue);
    }
    s_eventQueue.m_waitEventTypes = NULL;
    s_eventQueue.m_waitEventTypeCount = 0;
    pthread_mutex_unlock(&s_eventQueue.m_mutex);
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "exited NVEventWaitForEvents");
    return ret;
}

void NVEventUnhandledEvent(NVEvent *ev)
{
    if (s_supportPauseResume && (ev->m_type == NV_EVENT_QUIT || ev->m_type == NV_EVENT_PAUSE))
        __android_log_print(ANDROID_LOG_DEBUG, MODULE,
                            "C:/Projects/OSWrapper\\OS_AND/BUILD/jnilibs/nv_event/nv_event.cpp, %s, line(694): "
                            "\"supportPauseResume\" applications should handle NV_EVENT_PAUSE and NV_EVENT_QUIT",
                            "NVEventUnhandledEvent");
}

bool NVEventEGLInit()
{
    JNIEnv *jniEnv = NVThreadGetCurrentJNIEnv();
    int EGLVersion = 2;
    if (!jniEnv || !s_event_globalThiz)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: No valid JNI env in MakeCurrent");
        return false;
    }
    return jniEnv->CallBooleanMethod(s_event_globalThiz, s_initEGL, EGLVersion);
}

void NVEventEGLMakeCurrent()
{
    JNIEnv *jniEnv = NVThreadGetCurrentJNIEnv();
    if (!jniEnv || !s_event_globalThiz)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: No valid JNI env in MakeCurrent");
        return;
    }
    if (!jniEnv->CallBooleanMethod(s_event_globalThiz, s_makeCurrent))
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: MakeCurrent failed");
}

void NVEventEGLUnmakeCurrent()
{
    JNIEnv *jniEnv = NVThreadGetCurrentJNIEnv();
    if (!jniEnv || !s_event_globalThiz)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: No valid JNI env in UnMakeCurrent");
        return;
    }
    if (!jniEnv->CallBooleanMethod(s_event_globalThiz, s_unMakeCurrent))
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: UnMakeCurrent failed");
}

void NVEventEGLSwapBuffers()
{
    JNIEnv *jniEnv = NVThreadGetCurrentJNIEnv();
    if (!jniEnv || !s_event_globalThiz)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: No valid JNI env in SwapBuffers");
        return;
    }
    if (!jniEnv->CallBooleanMethod(s_event_globalThiz, s_swap))
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Error: SwapBuffers failed");
}

static void *NVEventMainLoopThreadFunc(void *)
{
    NVEventAppMain(0, NULL);
    unlockAll(&s_eventQueue.m_javaSync);
    s_alreadyFinishing = true;
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    env->CallVoidMethod(s_event_globalThiz, s_finish);
    return NULL;
}

static jboolean NVEventJNIInit(JNIEnv *env, jobject thiz, bool DoInit)
{
    NVEventInit(env, thiz);
    DoInitGraphics = DoInit;
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Calling NVEventAppInit");
    NVEventAppInit(0, NULL);

    jclass k = env->FindClass("com/nvidia/devtech/NvEventQueueActivity");
    jmethodID id = env->GetMethodID(k, "getSupportPauseResume", "()Z");
    if (id)
        s_supportPauseResume = env->CallBooleanMethod(s_event_globalThiz, id);
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "spawning thread support supportPauseResume %d",
                        s_supportPauseResume);
    s_alreadyFinishing = false;
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "No app jni");
    NVThreadSpawnJNIThread(&s_mainThread, NULL, MODULE, NVEventMainLoopThreadFunc, NULL);
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "thread spawned");
    return true;
}

static void NVEventCleanup(JNIEnv *env)
{
    NVEventShutdown();
    // RuntimeAdapter calls cleanup only after the native event thread has terminated.
    NvAPKShutdown();
}

static jboolean NVEventTouchEvent(JNIEnv *env, jobject thiz, jint action, jint mx, jint my)
{
    static jclass KeyCode_class = env->FindClass("android/view/MotionEvent");
    static jfieldID ACTION_DOWN_id = env->GetStaticFieldID(KeyCode_class, "ACTION_DOWN", "I");
    static jfieldID ACTION_UP_id = env->GetStaticFieldID(KeyCode_class, "ACTION_UP", "I");
    static int ACTION_DOWN = env->GetStaticIntField(KeyCode_class, ACTION_DOWN_id);
    static int ACTION_UP = env->GetStaticIntField(KeyCode_class, ACTION_UP_id);

    {
        NVEvent ev;
        ev.m_type = NV_EVENT_TOUCH;
        ev.m_data.m_touch.m_action = (ACTION_UP == action)     ? NV_TOUCHACTION_UP
                                     : (ACTION_DOWN == action) ? NV_TOUCHACTION_DOWN
                                                               : NV_TOUCHACTION_MOVE;
        ev.m_data.m_touch.m_x = mx;
        ev.m_data.m_touch.m_y = my;
        NVEventInsertNewest(&s_eventQueue, &ev);
    }
    return true;
}

static jboolean NVEventMultiTouchEvent4(JNIEnv *env, jobject thiz, jint action, jint count, jint mx1, jint my1,
                                        jint mx2, jint my2, jint mx3, jint my3, jint mx4, jint my4)
{
    return true;
}

// Matches: the action type stored by the if chain and then or-ed with the pointer bits keeps the original's dead store,
// and the two special cases have different shapes (so they aren't merged before being simplified)
static jboolean NVEventMultiTouchEvent(JNIEnv *env, jobject thiz, jint action, jint count, jint mx1, jint my1, jint mx2,
                                       jint my2)
{
    static jclass KeyCode_class = env->FindClass("android/view/MotionEvent");
    static jfieldID ACTION_DOWN_id = env->GetStaticFieldID(KeyCode_class, "ACTION_DOWN", "I");
    static jfieldID ACTION_UP_id = env->GetStaticFieldID(KeyCode_class, "ACTION_UP", "I");
    static jfieldID ACTION_CANCEL_id = env->GetStaticFieldID(KeyCode_class, "ACTION_CANCEL", "I");
    static jfieldID ACTION_POINTER_INDEX_MASK_id = env->GetStaticFieldID(KeyCode_class, "ACTION_POINTER_ID_MASK", "I");
    static int ACTION_DOWN = env->GetStaticIntField(KeyCode_class, ACTION_DOWN_id);
    static int ACTION_UP = env->GetStaticIntField(KeyCode_class, ACTION_UP_id);
    static int ACTION_CANCEL = env->GetStaticIntField(KeyCode_class, ACTION_CANCEL_id);
    static int ACTION_POINTER_INDEX_MASK = env->GetStaticIntField(KeyCode_class, ACTION_POINTER_INDEX_MASK_id);

    {
        NVEvent ev;
        int actionOnly = action & ~ACTION_POINTER_INDEX_MASK;
        // the pointers down, one bit each from NV_MULTITOUCH_POINTER_SHIFT: 1 for the first, 3 for both
        int maskOnly = ((count > 1) ? 3 : (count ? 1 : 0)) << NV_MULTITOUCH_POINTER_SHIFT;
        ev.m_type = NV_EVENT_MULTITOUCH;
        if (actionOnly == ACTION_UP)
            ev.m_data.m_multi.m_action = NV_MULTITOUCH_UP;
        else if (actionOnly == ACTION_DOWN)
            ev.m_data.m_multi.m_action = NV_MULTITOUCH_DOWN;
        else if (actionOnly == ACTION_CANCEL)
            ev.m_data.m_multi.m_action = NV_MULTITOUCH_CANCEL;
        else
            ev.m_data.m_multi.m_action = NV_MULTITOUCH_MOVE;
        ev.m_data.m_multi.m_action = (NVMultiTouchEventType)(ev.m_data.m_multi.m_action | maskOnly);
        ev.m_data.m_multi.m_x1 = mx1;
        ev.m_data.m_multi.m_y1 = my1;
        ev.m_data.m_multi.m_x2 = mx2;
        ev.m_data.m_multi.m_y2 = my2;
        // Android's ACTION_POINTER_UP (6: the first pointer lifted) and ACTION_POINTER_2_UP (0x106: the second),
        // which actionOnly doesn't catch: the event drops the lifted pointer's position
        if (action == NV_ACTION_POINTER_UP)
        {
            ev.m_data.m_multi.m_action = (NVMultiTouchEventType)(maskOnly | NV_MULTITOUCH_UP);
            ev.m_data.m_multi.m_x1 = 0;
            ev.m_data.m_multi.m_y1 = 0;
        }
        else if (action == NV_ACTION_POINTER_2_UP)
        {
            ev.m_data.m_multi.m_action =
                (NVMultiTouchEventType)((ev.m_data.m_multi.m_action & NV_MULTITOUCH_ACTION_MASK) |
                                        (1 << NV_MULTITOUCH_POINTER_SHIFT));
            ev.m_data.m_multi.m_x2 = 0;
            ev.m_data.m_multi.m_y2 = 0;
        }
        NVEventInsertNewest(&s_eventQueue, &ev);
    }
    return true;
}

static jboolean NVEventKeyEvent(JNIEnv *env, jobject thiz, jint action, jint keycode, jint unichar, jint metaState)
{
    static jclass KeyCode_class = env->FindClass("android/view/KeyEvent");
    static jfieldID ACTION_UP_id = env->GetStaticFieldID(KeyCode_class, "ACTION_UP", "I");
    static int ACTION_UP = env->GetStaticIntField(KeyCode_class, ACTION_UP_id);
    static int lastKeyAction;
    static int lastKeyCode;

    if (keycode < 256)
    {
        NVKeyCode code = s_keyMapping[keycode];
        // the activity reports the caps lock's state with its own actions: 3 when it turns on, 4 when it turns off
        if ((action == 3 || action == 4) && code == NV_KEYCODE_CAPS_LOCK)
        {
            capsLockOn = action == 3;
            return true;
        }
        if (code != NV_KEYCODE_NULL && (code != lastKeyCode || lastKeyAction != action))
        {
            NVEvent ev;
            ev.m_type = NV_EVENT_KEY;
            ev.m_data.m_key.m_action = (ACTION_UP == action) ? NV_KEYACTION_UP : NV_KEYACTION_DOWN;
            ev.m_data.m_key.m_code = code;
            ev.m_data.m_key.metaState = metaState;
            NVEventInsertNewest(&s_eventQueue, &ev);
        }
        lastKeyAction = action;
        lastKeyCode = code;
    }
    if (unichar && ACTION_UP != action)
    {
        NVEvent ev;
        ev.m_type = NV_EVENT_CHAR;
        ev.m_data.m_char.m_unichar = unichar;
        NVEventInsertNewest(&s_eventQueue, &ev);
    }
    return true;
}

static jboolean NVEventAccelerometerEvent(JNIEnv *env, jobject thiz, jfloat values0, jfloat values1, jfloat values2)
{
    if (!IsAndroidPaused)
    {
        NVEvent ev;
        ev.m_type = NV_EVENT_ACCEL;
        ev.m_data.m_accel.m_x = values0;
        ev.m_data.m_accel.m_y = values1;
        ev.m_data.m_accel.m_z = values2;
        NVEventInsertNewest(&s_eventQueue, &ev);
    }
    return true;
}

static void NVEventSetWindowSize(JNIEnv *env, jobject thiz, int w, int h)
{
    NVEvent ev;
    ev.m_type = NV_EVENT_WINDOW_SIZE;
    ev.m_data.m_size.m_w = w;
    ev.m_data.m_size.m_h = h;
    NVEventInsertNewest(&s_eventQueue, &ev);
}

static void NVEventQuitAndWait()
{
    if (!s_alreadyFinishing)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Posting quit event");
        s_eventQueue.m_headIndex = s_eventQueue.m_nextInsertIndex;
        NVEvent ev;
        ev.m_type = NV_EVENT_QUIT;
        NVEventInsertNewest(&s_eventQueue, &ev);
        unlockAll(&s_eventQueue.m_nativeSync);
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Waiting for main loop exit");
        pthread_join(s_mainThread, NULL);
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Main loop exited");
    }
}

static void NVEventResumeEvent()
{
    NVEventFlushQueue(&s_eventQueue);
    NVEvent ev;
    ev.m_type = NV_EVENT_RESUME;
    NVEventInsertNewest(&s_eventQueue, &ev);
}

static void NVEventPauseEvent()
{
    NVEventFlushQueue(&s_eventQueue);
    NVEvent ev;
    ev.m_type = NV_EVENT_PAUSE;
    NVEventInsertNewest(&s_eventQueue, &ev);
}

NVEventPlatformAppHandle NVEventGetPlatformAppHandle()
{
    return s_event_globalThiz;
}

void NVImeClosed()
{
    AND_KeyboardSoftClosed();
}

static void NVLowMemory()
{
    NVEventFlushQueue(&s_eventQueue);
    NVEvent ev;
    ev.m_type = NV_EVENT_LOMEM;
    NVEventInsertNewest(&s_eventQueue, &ev);
}

extern "C" void Java_com_nvidia_devtech_NvEventQueueActivity_jniNvAPKInit(JNIEnv *env, jobject clazz,
                                                                          jobject assetManager)
{
    NvAPKInit(clazz, assetManager);
}

JavaVM *globalVM;

extern "C" JavaVM *GetJavaVM()
{
    return globalVM;
}

static struct sigaction old_sa[65];

void android_sigaction(int signal, siginfo_t *info, void *reserved)
{
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "android_sigaction signal %d (%d %d %d)", signal, info->si_code,
                        info->si_errno, info->si_signo);
    OS_ApplicationEvent(OSET_Crash, NULL);
    old_sa[signal].sa_sigaction(signal, info, reserved);
}

extern "C" jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    JNIEnv *env;
    globalVM = vm;
    NVThreadInit(vm);
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "JNI_OnLoad called");
    if (vm->GetEnv((void **)&env, JNI_VERSION_1_4) != JNI_OK)
    {
        __android_log_print(ANDROID_LOG_DEBUG, MODULE, "Failed to get the environment using GetEnv()");
        return -1;
    }

    JNINativeMethod methods[] = {
        {"init", "(Z)Z", (void *)NVEventJNIInit},
        {"touchEvent", "(IIILandroid/view/MotionEvent;)Z", (void *)NVEventTouchEvent},
        {"multiTouchEvent", "(IIIIIILandroid/view/MotionEvent;)Z", (void *)NVEventMultiTouchEvent},
        {"multiTouchEvent4", "(IIIIIIIIIILandroid/view/MotionEvent;)Z", (void *)NVEventMultiTouchEvent4},
        {"keyEvent", "(IIIILandroid/view/KeyEvent;)Z", (void *)NVEventKeyEvent},
        {"accelerometerEvent", "(FFF)Z", (void *)NVEventAccelerometerEvent},
        {"cleanup", "()V", (void *)NVEventCleanup},
        {"setWindowSize", "(II)V", (void *)NVEventSetWindowSize},
        {"quitAndWait", "()V", (void *)NVEventQuitAndWait},
        {"resumeEvent", "()V", (void *)NVEventResumeEvent},
        {"pauseEvent", "()V", (void *)NVEventPauseEvent},
        {"imeClosed", "()V", (void *)NVImeClosed},
        {"lowMemoryEvent", "()V", (void *)NVLowMemory},
    };
    jclass k = env->FindClass("com/nvidia/devtech/NvEventQueueActivity");
    env->RegisterNatives(k, methods, sizeof(methods) / sizeof(methods[0]));
    __android_log_print(ANDROID_LOG_DEBUG, MODULE, "RegisterNatives %d", sizeof(methods) / sizeof(methods[0]));

    s_initEGL = env->GetMethodID(k, "InitEGLAndGLES2", "(I)Z");
    s_finish = env->GetMethodID(k, "finish", "()V");
    s_swap = env->GetMethodID(k, "swapBuffers", "()Z");
    s_makeCurrent = env->GetMethodID(k, "makeCurrent", "()Z");
    s_unMakeCurrent = env->GetMethodID(k, "unMakeCurrent", "()Z");

    struct sigaction *handler = (struct sigaction *)malloc(sizeof(struct sigaction));
    handler->sa_sigaction = android_sigaction;
    sigemptyset(&handler->sa_mask);
    handler->sa_flags = SA_SIGINFO;
    sigaction(SIGILL, handler, &old_sa[SIGILL]);
    sigaction(SIGABRT, handler, &old_sa[SIGABRT]);
    sigaction(SIGBUS, handler, &old_sa[SIGBUS]);
    sigaction(SIGFPE, handler, &old_sa[SIGFPE]);
    sigaction(SIGSEGV, handler, &old_sa[SIGSEGV]);
    sigaction(SIGSTKFLT, handler, &old_sa[SIGSTKFLT]);
    sigaction(SIGPIPE, handler, &old_sa[SIGPIPE]);
    return JNI_VERSION_1_4;
}
