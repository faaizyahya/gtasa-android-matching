// Part of the Code/Android/OSWrapperInt.cpp unity build.
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <map>
#include <new>
#include <pthread.h>
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_standalone.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_callback_file.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_contract.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_thread/nv_thread.h"
#include "OSWrapper/OS_BASE/LIB/LIBArray.h"

static AAssetManager *s_manager;
static jobject s_asset_manager_ref;
static jobject s_generation_provider;
static jmethodID s_provider_open;
static jmethodID s_provider_read;
static jmethodID s_provider_seek;
static jmethodID s_provider_tell;
static jmethodID s_provider_size;
static jmethodID s_provider_eof;
static jmethodID s_provider_close;
static jmethodID s_provider_shutdown;
static OSArray<char *> assetsFiles;
static char *s_assets_buffer;
char **names;

namespace
{
enum Backend
{
    ASSET_MANAGER_FILE,
    GENERATION_FILE
};
struct NativeFile
{
    Backend backend;
    AAsset *asset;
    NvAPKCallbackFile *callback;
};
class NativeMutexGuard
{
public:
    explicit NativeMutexGuard(pthread_mutex_t *mutex)
        : m_mutex(mutex)
    {
        pthread_mutex_lock(m_mutex);
    }
    NativeMutexGuard(const NativeMutexGuard &) = delete;
    NativeMutexGuard &operator=(const NativeMutexGuard &) = delete;
    ~NativeMutexGuard() { pthread_mutex_unlock(m_mutex); }

private:
    pthread_mutex_t *m_mutex;
};

pthread_mutex_t s_files_mutex = PTHREAD_MUTEX_INITIALIZER;
std::map<uintptr_t, NativeFile> s_files;
uintptr_t s_next_token = 1;
bool s_accepting_files = false;

// The integer token is an opaque ABI value and is only used as a map key, never dereferenced.
uintptr_t keyOf(NvAPKFile *file)
{
    return reinterpret_cast<uintptr_t>(file);
}

bool clearException(JNIEnv *env)
{
    if (!env || !env->ExceptionCheck())
        return false;
    env->ExceptionClear();
    return true;
}

bool providerUsable()
{
    return s_generation_provider && s_provider_open && s_provider_read && s_provider_seek && s_provider_tell &&
           s_provider_size && s_provider_eof && s_provider_close;
}

void closeJavaHandle(JNIEnv *env, jint handle)
{
    if (!env || !providerUsable() || handle <= 0)
        return;
    env->CallVoidMethod(s_generation_provider, s_provider_close, handle);
    clearException(env);
}

struct JavaCallbackContext
{
    jint handle;
};

int64_t javaSize(void *opaque)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!env || !context || !providerUsable())
        return -1;
    jlong result = env->CallLongMethod(s_generation_provider, s_provider_size, context->handle);
    return clearException(env) || result < 0 ? -1 : (int64_t)result;
}

int64_t javaTell(void *opaque)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!env || !context || !providerUsable())
        return -1;
    jlong result = env->CallLongMethod(s_generation_provider, s_provider_tell, context->handle);
    return clearException(env) || result < 0 ? -1 : (int64_t)result;
}

int64_t javaSeek(void *opaque, int64_t position)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!env || !context || !providerUsable())
        return -1;
    jlong result =
        env->CallLongMethod(s_generation_provider, s_provider_seek, context->handle, (jlong)position, (jint)SEEK_SET);
    return clearException(env) || result < 0 ? -1 : (int64_t)result;
}

int64_t javaRead(void *opaque, void *destination, size_t byteCount)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!env || !context || !providerUsable() || !destination || byteCount == 0 || byteCount > 64 * 1024)
        return -1;
    jbyteArray buffer = env->NewByteArray((jsize)byteCount);
    if (!buffer || clearException(env))
        return -1;
    jint result =
        env->CallIntMethod(s_generation_provider, s_provider_read, context->handle, buffer, (jint)0, (jint)byteCount);
    bool failed = clearException(env) || result < 0 || (size_t)result > byteCount;
    if (!failed && result > 0)
        env->GetByteArrayRegion(buffer, 0, result, (jbyte *)destination);
    failed = failed || clearException(env);
    env->DeleteLocalRef(buffer);
    return failed ? -1 : (int64_t)result;
}

bool javaEof(void *opaque)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!env || !context || !providerUsable())
        return true;
    jboolean result = env->CallBooleanMethod(s_generation_provider, s_provider_eof, context->handle);
    return clearException(env) || result != JNI_FALSE;
}

void javaClose(void *opaque)
{
    JavaCallbackContext *context = (JavaCallbackContext *)opaque;
    if (!context)
        return;
    closeJavaHandle(NVThreadGetCurrentJNIEnv(), context->handle);
    delete context;
}

const NvAPKCallbackOps s_java_callback_ops = {javaSize, javaTell, javaSeek, javaRead, javaEof, javaClose};

bool initializeProvider(JNIEnv *env, jobject activity)
{
    if (!env || !activity)
        return false;
    jclass activityClass = env->GetObjectClass(activity);
    if (!activityClass)
    {
        clearException(env);
        return false;
    }
    jmethodID getFilesDir = env->GetMethodID(activityClass, "getFilesDir", "()Ljava/io/File;");
    jobject filesDir = getFilesDir ? env->CallObjectMethod(activity, getFilesDir) : NULL;
    bool failed = clearException(env);
    env->DeleteLocalRef(activityClass);
    if (failed || !filesDir)
        return false;

    jclass providerClass = env->FindClass("id/indoroleplay/android/GenerationApkAssetProvider");
    if (!providerClass)
    {
        clearException(env);
        env->DeleteLocalRef(filesDir);
        return false;
    }
    jmethodID constructor = env->GetMethodID(providerClass, "<init>", "(Ljava/io/File;)V");
    jobject localProvider = constructor ? env->NewObject(providerClass, constructor, filesDir) : NULL;
    failed = clearException(env);
    env->DeleteLocalRef(filesDir);
    if (failed || !localProvider)
    {
        env->DeleteLocalRef(providerClass);
        return false;
    }

    s_provider_open = env->GetMethodID(providerClass, "openEntry", "(Ljava/lang/String;)I");
    s_provider_read = env->GetMethodID(providerClass, "readEntry", "(I[BII)I");
    s_provider_seek = env->GetMethodID(providerClass, "seekEntry", "(IJI)J");
    s_provider_tell = env->GetMethodID(providerClass, "tellEntry", "(I)J");
    s_provider_size = env->GetMethodID(providerClass, "sizeEntry", "(I)J");
    s_provider_eof = env->GetMethodID(providerClass, "eofEntry", "(I)Z");
    s_provider_close = env->GetMethodID(providerClass, "closeEntry", "(I)V");
    s_provider_shutdown = env->GetMethodID(providerClass, "close", "()V");
    failed = clearException(env);
    if (!failed && s_provider_open && s_provider_read && s_provider_seek && s_provider_tell && s_provider_size &&
        s_provider_eof && s_provider_close && s_provider_shutdown)
    {
        s_generation_provider = env->NewGlobalRef(localProvider);
        failed = clearException(env) || !s_generation_provider;
    }
    else
        failed = true;
    env->DeleteLocalRef(localProvider);
    env->DeleteLocalRef(providerClass);
    if (failed)
    {
        s_provider_open = s_provider_read = s_provider_seek = s_provider_tell = NULL;
        s_provider_size = s_provider_eof = s_provider_close = s_provider_shutdown = NULL;
        return false;
    }
    return true;
}
}  // namespace

void NvAPKInit(jobject activity, jobject assetManager)
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    if (!env || !assetManager)
        return;
    NvAPKShutdown();
    s_asset_manager_ref = env->NewGlobalRef(assetManager);
    if (clearException(env) || !s_asset_manager_ref)
    {
        s_asset_manager_ref = NULL;
        return;
    }
    s_manager = AAssetManager_fromJava(env, s_asset_manager_ref);
    clearException(env);
    initializeProvider(env, activity);  // An absent/invalid generation must not prevent bundled assets from working.
    {
        NativeMutexGuard lock(&s_files_mutex);
        s_accepting_files = s_manager != NULL || providerUsable();
    }

    // assetfile.txt lists packaged Android assets, one per line, using AssetManager-relative names.
    NvAPKFile *file = NvAPKOpen("assetfile.txt");
    if (file)
    {
        size_t size = NvAPKSize(file);
        if (size <= 1024 * 1024)
        {
            char *buff = (char *)malloc(size + 1);
            if (buff)
            {
                size_t num = NvAPKRead(buff, 1, size, file);
                buff[num] = 0;
                int i;
                char *start = buff;
                bool isWhiteSpace = false;
                assetsFiles.Clear();
                for (i = 0; i < (int)num; i++)
                {
                    if (buff[i] == '\r' || buff[i] == '\n')
                    {
                        buff[i] = 0;
                        if (!isWhiteSpace && start < buff + i)
                            assetsFiles.Add(start);
                        start = buff + i + 1;
                        isWhiteSpace = true;
                    }
                    else
                        isWhiteSpace = false;
                }
                if (start < buff + num)
                {
                    buff[num] = 0;
                    assetsFiles.Add(start);
                }
                s_assets_buffer = buff;
            }
        }
        NvAPKClose(file);
    }
}

const char *FindFileName(const char *path)
{
    if (!path)
        return NULL;
    for (int i = 0; i < (int)assetsFiles.n(); i++)
    {
        if (assetsFiles[i] && !strcasecmp(path, assetsFiles[i]))
            return assetsFiles[i];
    }
    return path;
}

NvAPKFile *NvAPKOpen(const char *path)
{
    if (!path || !*path)
        return NULL;
    const char *newPath = FindFileName(path);
    AAsset *asset = s_manager ? AAssetManager_open(s_manager, newPath, AASSET_MODE_UNKNOWN) : NULL;
    NativeFile record;
    record.backend = ASSET_MANAGER_FILE;
    record.asset = asset;
    record.callback = NULL;
    if (!asset)
    {
        // Java accepts only the fixed "assets/..." allowlist; no caller path is used as a filesystem path.
        char zipName[512];
        size_t length = strlen(newPath);
        const char prefix[] = "assets/";
        bool alreadyPrefixed = length >= sizeof(prefix) - 1 && strncmp(newPath, prefix, sizeof(prefix) - 1) == 0;
        if (length >= sizeof(zipName) || (!alreadyPrefixed && length + sizeof(prefix) > sizeof(zipName)))
            return NULL;
        if (alreadyPrefixed)
            memcpy(zipName, newPath, length + 1);
        else
        {
            memcpy(zipName, prefix, sizeof(prefix) - 1);
            memcpy(zipName + sizeof(prefix) - 1, newPath, length + 1);
        }
        JNIEnv *env = NVThreadGetCurrentJNIEnv();
        if (!env)
            return NULL;
        NativeMutexGuard lock(&s_files_mutex);
        if (!s_accepting_files || !providerUsable())
            return NULL;
        jstring entryName = env->NewStringUTF(zipName);
        if (!entryName || clearException(env))
            return NULL;
        jint handle = env->CallIntMethod(s_generation_provider, s_provider_open, entryName);
        bool failed = clearException(env);
        env->DeleteLocalRef(entryName);
        if (failed || handle <= 0)
            return NULL;
        JavaCallbackContext *context = new (std::nothrow) JavaCallbackContext;
        if (!context)
        {
            closeJavaHandle(env, handle);
            return NULL;
        }
        context->handle = handle;
        record.callback = new (std::nothrow) NvAPKCallbackFile(context, &s_java_callback_ops);
        if (!record.callback)
        {
            javaClose(context);
            return NULL;
        }
        record.backend = GENERATION_FILE;
    }
    else if (!s_accepting_files)
    {
        AAsset_close(asset);
        return NULL;
    }
    NativeMutexGuard lock(&s_files_mutex);
    if (!s_accepting_files)
    {
        if (record.backend == ASSET_MANAGER_FILE)
            AAsset_close(record.asset);
        else
        {
            record.callback->close();
            delete record.callback;
        }
        return NULL;
    }
    uintptr_t token = s_next_token++;
    if (token == 0)
        token = s_next_token++;
    s_files[token] = record;
    return reinterpret_cast<NvAPKFile *>(token);
}

void NvAPKClose(NvAPKFile *file)
{
    if (!file)
        return;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(file));
    if (it == s_files.end())
        return;
    if (it->second.backend == ASSET_MANAGER_FILE)
        AAsset_close(it->second.asset);
    else
    {
        it->second.callback->close();
        delete it->second.callback;
    }
    s_files.erase(it);
}

int NvAPKGetc(NvAPKFile *stream)
{
    unsigned char value;
    return NvAPKRead(&value, 1, 1, stream) == 1 ? value : -1;
}

char *NvAPKGets(char *s, int size, NvAPKFile *stream)
{
    if (!s || size <= 0 || !stream)
        return NULL;
    int i = 0;
    while (i + 1 < size)
    {
        int value = NvAPKGetc(stream);
        if (value < 0)
            break;
        s[i++] = (char)value;
        if (value == '\n')
            break;
    }
    if (i == 0)
        return NULL;
    s[i] = 0;
    return s;
}

size_t NvAPKSize(NvAPKFile *stream)
{
    if (!stream)
        return 0;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(stream));
    if (it == s_files.end())
        return 0;
    if (it->second.backend == ASSET_MANAGER_FILE)
        return (size_t)AAsset_getLength(it->second.asset);
    int64_t size = it->second.callback ? it->second.callback->size() : -1;
    return size < 0 || (uint64_t)size > SIZE_MAX ? 0 : (size_t)size;
}

long int NvAPKSeek(NvAPKFile *stream, long int offset, int type)
{
    if (!stream)
        return -1;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(stream));
    if (it == s_files.end())
        return -1;
    if (it->second.backend == GENERATION_FILE)
        return it->second.callback ? it->second.callback->seek((int64_t)offset, type) : -1;
    uint64_t size;
    uint64_t current;
    off_t assetSize = AAsset_getLength(it->second.asset);
    off_t remaining = AAsset_getRemainingLength(it->second.asset);
    if (assetSize < 0 || remaining < 0 || remaining > assetSize)
        return -1;
    size = (uint64_t)assetSize;
    current = size - (uint64_t)remaining;
    uint64_t target = 0;
    if (!NvAPKComputeSeekTarget(size, current, (int64_t)offset, type, &target) || target > LONG_MAX)
        return -1;
    return AAsset_seek(it->second.asset, (off_t)target, SEEK_SET) == (off_t)target ? 0 : -1;
}

long int NvAPKTell(NvAPKFile *stream)
{
    if (!stream)
        return -1;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(stream));
    if (it == s_files.end())
        return -1;
    if (it->second.backend == ASSET_MANAGER_FILE)
    {
        off_t size = AAsset_getLength(it->second.asset);
        off_t remaining = AAsset_getRemainingLength(it->second.asset);
        return remaining < 0 || remaining > size ? -1 : (long int)(size - remaining);
    }
    if (!it->second.callback)
        return -1;
    int64_t position = it->second.callback->tell();
    return position < 0 || position > LONG_MAX ? -1 : (long int)position;
}

size_t NvAPKRead(void *ptr, size_t size, size_t nmemb, NvAPKFile *stream)
{
    if (!ptr || !stream || size == 0 || nmemb == 0 || nmemb > SIZE_MAX / size)
        return 0;
    size_t requested = size * nmemb;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(stream));
    if (it == s_files.end())
        return 0;
    if (it->second.backend == ASSET_MANAGER_FILE)
    {
        int read = AAsset_read(it->second.asset, ptr, requested > INT_MAX ? INT_MAX : (int)requested);
        return read <= 0 ? 0 : NvAPKCompleteElements(size, requested, (size_t)read);
    }
    return it->second.callback ? it->second.callback->read(ptr, size, nmemb) : 0;
}

int NvAPKEOF(NvAPKFile *stream)
{
    if (!stream)
        return 1;
    NativeMutexGuard lock(&s_files_mutex);
    std::map<uintptr_t, NativeFile>::iterator it = s_files.find(keyOf(stream));
    if (it == s_files.end())
        return 1;
    if (it->second.backend == ASSET_MANAGER_FILE)
        return AAsset_getRemainingLength(it->second.asset) <= 0;
    return !it->second.callback || it->second.callback->eof();
}

void NvAPKShutdown()
{
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    NativeMutexGuard lock(&s_files_mutex);
    s_accepting_files = false;
    for (std::map<uintptr_t, NativeFile>::iterator it = s_files.begin(); it != s_files.end(); ++it)
    {
        if (it->second.backend == ASSET_MANAGER_FILE)
            AAsset_close(it->second.asset);
        else
        {
            it->second.callback->close();
            delete it->second.callback;
        }
    }
    s_files.clear();
    if (env && s_generation_provider)
    {
        if (s_provider_shutdown)
        {
            env->CallVoidMethod(s_generation_provider, s_provider_shutdown);
            clearException(env);
        }
        env->DeleteGlobalRef(s_generation_provider);
    }
    s_generation_provider = NULL;
    s_provider_open = s_provider_read = s_provider_seek = s_provider_tell = NULL;
    s_provider_size = s_provider_eof = s_provider_close = s_provider_shutdown = NULL;
    if (env && s_asset_manager_ref)
        env->DeleteGlobalRef(s_asset_manager_ref);
    s_asset_manager_ref = NULL;
    s_manager = NULL;
    assetsFiles.Clear();
    free(s_assets_buffer);
    s_assets_buffer = NULL;
}
