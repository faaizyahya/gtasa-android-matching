#pragma once

#include <stddef.h>
#include <stdint.h>
#include "OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_contract.h"

struct NvAPKCallbackOps
{
    int64_t (*size)(void *context);
    int64_t (*tell)(void *context);
    int64_t (*seek)(void *context, int64_t absoluteOffset);
    int64_t (*read)(void *context, void *destination, size_t byteCount);
    bool (*eof)(void *context);
    void (*close)(void *context);
};

/** Callback stream contract shared by the production JNI adapter and native host tests. */
class NvAPKCallbackFile
{
public:
    NvAPKCallbackFile(void *context, const NvAPKCallbackOps *ops)
        : m_context(context),
          m_ops(ops),
          m_closed(false)
    {
    }
    NvAPKCallbackFile(const NvAPKCallbackFile &) = delete;
    NvAPKCallbackFile &operator=(const NvAPKCallbackFile &) = delete;
    ~NvAPKCallbackFile() { close(); }

    bool valid() const
    {
        return !m_closed && m_context && m_ops && m_ops->size && m_ops->tell && m_ops->seek && m_ops->read &&
               m_ops->eof && m_ops->close;
    }

    int64_t size() const
    {
        if (!valid())
            return -1;
        int64_t value = m_ops->size(m_context);
        return value < 0 ? -1 : value;
    }

    int64_t tell() const
    {
        if (!valid())
            return -1;
        int64_t value = m_ops->tell(m_context);
        int64_t length = size();
        return value < 0 || length < 0 || value > length ? -1 : value;
    }

    int seek(int64_t offset, int origin)
    {
        int64_t length = size();
        int64_t current = tell();
        if (length < 0 || current < 0)
            return -1;
        uint64_t target = 0;
        if (!NvAPKComputeSeekTarget((uint64_t)length, (uint64_t)current, offset, origin, &target) || target > INT64_MAX)
            return -1;
        return m_ops->seek(m_context, (int64_t)target) == (int64_t)target ? 0 : -1;
    }

    size_t read(void *destination, size_t elementSize, size_t elementCount)
    {
        if (!valid() || !destination || elementSize == 0 || elementCount == 0 || elementCount > SIZE_MAX / elementSize)
            return 0;
        size_t requested = elementSize * elementCount;
        size_t bounded = requested > 64 * 1024 ? 64 * 1024 : requested;
        int64_t actual = m_ops->read(m_context, destination, bounded);
        if (actual <= 0)
            return 0;
        return NvAPKCompleteElements(elementSize, requested, (size_t)actual);
    }

    bool eof() const { return !valid() || m_ops->eof(m_context); }

    void close()
    {
        if (m_closed)
            return;
        m_closed = true;
        if (m_context && m_ops && m_ops->close)
            m_ops->close(m_context);
        m_context = NULL;
    }

private:
    void *m_context;
    const NvAPKCallbackOps *m_ops;
    bool m_closed;
};
