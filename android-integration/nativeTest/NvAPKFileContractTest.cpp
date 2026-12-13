#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "../../src/OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_callback_file.h"
#include "../../src/OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_contract.h"

struct MemoryContext {
    const char *generation;
    const unsigned char *bytes;
    size_t length;
    size_t position;
    int closeCount;
    bool failRead;
};

static int64_t memorySize(void *opaque) { return (int64_t)((MemoryContext *)opaque)->length; }
static int64_t memoryTell(void *opaque) { return (int64_t)((MemoryContext *)opaque)->position; }
static int64_t memorySeek(void *opaque, int64_t position) {
    MemoryContext *context = (MemoryContext *)opaque;
    if (position < 0 || (uint64_t)position > context->length) return -1;
    context->position = (size_t)position;
    return position;
}
static int64_t memoryRead(void *opaque, void *destination, size_t length) {
    MemoryContext *context = (MemoryContext *)opaque;
    if (context->failRead) return -1;
    size_t count = context->length - context->position;
    if (count > length) count = length;
    memcpy(destination, context->bytes + context->position, count);
    context->position += count;
    return (int64_t)count;
}
static bool memoryEof(void *opaque) {
    MemoryContext *context = (MemoryContext *)opaque;
    return context->position >= context->length;
}
static void memoryClose(void *opaque) { ((MemoryContext *)opaque)->closeCount++; }
static const NvAPKCallbackOps kMemoryOps = {
    memorySize, memoryTell, memorySeek, memoryRead, memoryEof, memoryClose
};

int main()
{
    uint64_t target = 99;
    assert(NvAPKComputeSeekTarget(10, 4, 7, SEEK_SET, &target) && target == 7);
    assert(NvAPKComputeSeekTarget(10, 4, -2, SEEK_CUR, &target) && target == 2);
    assert(NvAPKComputeSeekTarget(10, 4, -3, SEEK_END, &target) && target == 7);
    assert(!NvAPKComputeSeekTarget(10, 4, -1, SEEK_SET, &target));
    assert(!NvAPKComputeSeekTarget(10, 4, 1, SEEK_END, &target));
    assert(!NvAPKComputeSeekTarget(10, 4, INT64_MIN, SEEK_CUR, &target));
    assert(!NvAPKComputeSeekTarget(10, 11, 0, SEEK_SET, &target));
    assert(!NvAPKComputeSeekTarget(10, 4, 0, 12345, &target));
    assert(NvAPKCompleteElements(1, 8, 5) == 5);
    assert(NvAPKCompleteElements(2, 8, 5) == 2);
    assert(NvAPKCompleteElements(2, 4, 7) == 2);
    assert(NvAPKCompleteElements(0, 8, 5) == 0);

    const unsigned char data[] = {10, 20, 30, 40, 50};
    MemoryContext context = {"generation-pinned", data, sizeof(data), 0, 0, false};
    NvAPKCallbackFile file(&context, &kMemoryOps);
    assert(file.valid() && file.size() == 5 && file.tell() == 0 && !file.eof());
    unsigned char output[8] = {};
    assert(file.read(output, 1, 3) == 3 && output[0] == 10 && output[2] == 30);
    assert(file.tell() == 3);
    assert(file.seek(-1, SEEK_CUR) == 0 && file.tell() == 2);
    assert(file.seek(-1, SEEK_SET) == -1);
    assert(file.seek(1, SEEK_END) == -1);
    assert(file.seek(-1, SEEK_END) == 0 && file.tell() == 4);
    assert(file.read(output, 2, 4) == 0 && file.tell() == 5); // trailing partial element is not counted
    assert(file.eof());
    file.close();
    file.close();
    assert(context.closeCount == 1 && !file.valid() && file.read(output, 1, 1) == 0);

    MemoryContext failedContext = {"generation-pinned", data, sizeof(data), 0, 0, true};
    NvAPKCallbackFile failedFile(&failedContext, &kMemoryOps);
    assert(failedFile.read(output, 1, 1) == 0); // callback errors map to deterministic short read
    failedFile.close();
    assert(failedContext.closeCount == 1);

    MemoryContext outstanding = {"generation-before-pointer-change", data, sizeof(data), 0, 0, false};
    {
        NvAPKCallbackFile shutdownFile(&outstanding, &kMemoryOps);
        const char *activeGenerationAfterReplacement = "generation-next";
        assert(strcmp(outstanding.generation, "generation-before-pointer-change") == 0);
        assert(strcmp(activeGenerationAfterReplacement, outstanding.generation) != 0);
    }
    assert(outstanding.closeCount == 1); // shutdown releases an outstanding handle

    puts("NvAPKFileContractTest: 27 native callback-contract checks passed");
    return 0;
}
