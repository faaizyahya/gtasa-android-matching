// Partial: declarations are added as decompiled units need them (NVIDIA's nv_apk_file, modified by War Drum;
// docs/third-party.md). Types and names from the DWARF of OSWrapperInt.cpp.
#pragma once

#include <jni.h>
#include <stddef.h>

// Opaque token managed by nv_apk_file.cpp. Callers must never dereference it.
typedef void NvAPKFile;

void NvAPKInit(jobject activity, jobject assetManager);
void NvAPKShutdown();
NvAPKFile *NvAPKOpen(const char *path);
void NvAPKClose(NvAPKFile *file);
int NvAPKGetc(NvAPKFile *stream);
char *NvAPKGets(char *s, int size, NvAPKFile *stream);
size_t NvAPKSize(NvAPKFile *stream);
long int NvAPKSeek(NvAPKFile *stream, long int offset, int type);
long int NvAPKTell(NvAPKFile *stream);
size_t NvAPKRead(void *ptr, size_t size, size_t nmemb, NvAPKFile *stream);
int NvAPKEOF(NvAPKFile *stream);
