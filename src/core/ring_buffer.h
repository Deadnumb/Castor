#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace castor::core {

// Cache-line-aligned lock-free single-producer / single-consumer (SPSC) byte ring buffer.
// Capacity is rounded up to a power of two so index masking avoids integer division.
class SpscByteRingBuffer {
public:
    explicit SpscByteRingBuffer(std::size_t minCapacity = 262144)
        : m_capacity(nextPowerOfTwo(std::max<std::size_t>(minCapacity, 1024)))
        , m_mask(m_capacity - 1)
        , m_buffer(m_capacity)
    {
    }

    std::size_t capacity() const noexcept { return m_capacity; }

    std::size_t availableRead() const noexcept
    {
        const std::size_t w = m_writePos.load(std::memory_order_acquire);
        const std::size_t r = m_readPos.load(std::memory_order_relaxed);
        return w - r;
    }

    std::size_t availableWrite() const noexcept
    {
        const std::size_t w = m_writePos.load(std::memory_order_relaxed);
        const std::size_t r = m_readPos.load(std::memory_order_acquire);
        return m_capacity - (w - r);
    }

    std::size_t write(const std::uint8_t *src, std::size_t len) noexcept
    {
        if (!src || len == 0) return 0;
        const std::size_t w = m_writePos.load(std::memory_order_relaxed);
        const std::size_t r = m_readPos.load(std::memory_order_acquire);
        const std::size_t freeSpace = m_capacity - (w - r);
        const std::size_t toWrite = std::min(len, freeSpace);
        if (toWrite == 0) return 0;

        const std::size_t start = w & m_mask;
        const std::size_t firstChunk = std::min(toWrite, m_capacity - start);
        std::memcpy(m_buffer.data() + start, src, firstChunk);
        if (toWrite > firstChunk) {
            std::memcpy(m_buffer.data(), src + firstChunk, toWrite - firstChunk);
        }
        m_writePos.store(w + toWrite, std::memory_order_release);
        return toWrite;
    }

    std::size_t read(std::uint8_t *dst, std::size_t maxLen) noexcept
    {
        if (!dst || maxLen == 0) return 0;
        const std::size_t w = m_writePos.load(std::memory_order_acquire);
        const std::size_t r = m_readPos.load(std::memory_order_relaxed);
        const std::size_t avail = w - r;
        const std::size_t toRead = std::min(maxLen, avail);
        if (toRead == 0) return 0;

        const std::size_t start = r & m_mask;
        const std::size_t firstChunk = std::min(toRead, m_capacity - start);
        std::memcpy(dst, m_buffer.data() + start, firstChunk);
        if (toRead > firstChunk) {
            std::memcpy(dst + firstChunk, m_buffer.data(), toRead - firstChunk);
        }
        m_readPos.store(r + toRead, std::memory_order_release);
        return toRead;
    }

    void clear() noexcept
    {
        m_readPos.store(m_writePos.load(std::memory_order_acquire), std::memory_order_release);
    }

private:
    static std::size_t nextPowerOfTwo(std::size_t v) noexcept
    {
        std::size_t p = 1;
        while (p < v) p <<= 1;
        return p;
    }

    const std::size_t m_capacity;
    const std::size_t m_mask;
    std::vector<std::uint8_t> m_buffer;

    alignas(64) std::atomic<std::size_t> m_writePos{0};
    alignas(64) std::atomic<std::size_t> m_readPos{0};
};

} // namespace castor::core
