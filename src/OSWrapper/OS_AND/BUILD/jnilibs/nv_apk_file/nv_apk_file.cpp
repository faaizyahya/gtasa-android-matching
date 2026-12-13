// OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file.cpp: part of the Code/Android/OSWrapperInt.cpp unity build (see its first comment).
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file.h"
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_thread/nv_thread.h"
#include "OSWrapper/OS_BASE/LIB/LIBArray.h"

static AAssetManager *s_manager;
static OSArray<char *> assetsFiles;
char **names;

const char *FindFileName(const char *path);

void NvAPKInit(jobject assetManager)
{
    jobject assMan = assetManager;
    JNIEnv *env = NVThreadGetCurrentJNIEnv();
    jobject global_asset_manager = env->NewGlobalRef(assMan);
    s_manager = AAssetManager_fromJava(env, global_asset_manager);
    // assetfile.txt lists the APK's assets, one per line: NvAPKOpen opens a file by its listed spelling (the asset
    // manager's names are case-sensitive)
    NvAPKFile *file = NvAPKOpen("assetfile.txt");
    if (file)
    {
        size_t size = NvAPKSize(file);
        char *buff = (char *)malloc(size + 1);
        int num = NvAPKRead(buff, 1, size, file);
        int lineCount = 0;
        char *start = buff;
        int isWhiteSpace = 0;
        int i;
        assetsFiles.Clear();
        for (i = 0; i < size; i++)
        {
            if (buff[i] == '\r' || buff[i] == '\n')
            {
                buff[i] = 0;
                if (!isWhiteSpace)
                {
                    assetsFiles.Add(start);
                    lineCount++;
                }
                start = buff + i + 1;
                isWhiteSpace = 1;
            }
            else
                isWhiteSpace = 0;
        }
        // original bug: buff - start is never positive, so a last line without a line break is left out
        if (buff - start >= 3)
        {
            buff[i] = 0;
            assetsFiles.Add(start);
        }
    }
}

const char *FindFileName(const char *path)
{
    for (int i = 0; i < assetsFiles.n(); i++)
    {
        if (!strcasecmp(path, assetsFiles[i]))
            return assetsFiles[i];
    }
    return path;
}

NvAPKFile *NvAPKOpen(const char *path)
{
    const char *newPath = FindFileName(path);
    NvAPKFile *file = (NvAPKFile *)AAssetManager_open(s_manager, newPath, AASSET_MODE_UNKNOWN);
    return file;
}

void NvAPKClose(NvAPKFile *file)
{
    AAsset_close((AAsset *)file);
}

int NvAPKGetc(NvAPKFile *stream)
{
    char buff;
    AAsset_read((AAsset *)stream, &buff, 1);
    return buff;
}

char *NvAPKGets(char *s, int size, NvAPKFile *stream)
{
    int i;
    char *d = s;
    while (size > 1 && !NvAPKEOF(stream))
    {
        NvAPKRead(d, 1, 1, stream);
        size--;
        if (*d++ == '\n')
            size = 0;
    }
    *d = 0;
    return s;
}

size_t NvAPKSize(NvAPKFile *stream)
{
    return AAsset_getLength((AAsset *)stream);
}

long int NvAPKSeek(NvAPKFile *stream, long int offset, int type)
{
    return AAsset_seek((AAsset *)stream, offset, type) == -1 ? -1 : 0;
}

long int NvAPKTell(NvAPKFile *stream)
{
    return NvAPKSize(stream) - AAsset_getRemainingLength((AAsset *)stream);
}

size_t NvAPKRead(void *ptr, size_t size, size_t nmemb, NvAPKFile *stream)
{
    jint readLength = size * nmemb;
    int avail = NvAPKSize(stream) - NvAPKTell(stream);
    if (readLength > avail)
        readLength = avail;
    return AAsset_read((AAsset *)stream, ptr, readLength) / (size ? size : 1);
}

int NvAPKEOF(NvAPKFile *stream)
{
    int rv = NvAPKTell(stream) >= NvAPKSize(stream);
    return rv;
}
