#pragma once

#include <google/protobuf/arena.h>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace castor::contracts {

// Reusable Arena backing block that minimizes heap churn on control-plane RPC paths.
// Callers allocate transient Protobuf messages inside the Arena and invoke reset()
// between requests so the initial block is reused without repeated heap allocation.
class ArenaBuffer {
public:
    static constexpr std::size_t kDefaultInitialBlockBytes = 64u * 1024u;

    explicit ArenaBuffer(std::size_t initialBlockBytes = kDefaultInitialBlockBytes)
        : m_block(initialBlockBytes > 0 ? initialBlockBytes : kDefaultInitialBlockBytes)
        , m_arena(makeOptions(m_block))
    {
    }

    ArenaBuffer(const ArenaBuffer &) = delete;
    ArenaBuffer &operator=(const ArenaBuffer &) = delete;
    ArenaBuffer(ArenaBuffer &&) = delete;
    ArenaBuffer &operator=(ArenaBuffer &&) = delete;

    google::protobuf::Arena &arena() noexcept { return m_arena; }
    const google::protobuf::Arena &arena() const noexcept { return m_arena; }

    template <typename T, typename... Args>
    T *create(Args &&...args)
    {
        return google::protobuf::Arena::Create<T>(&m_arena, std::forward<Args>(args)...);
    }

    std::uint64_t reset() noexcept { return m_arena.Reset(); }

    std::uint64_t spaceAllocated() const noexcept { return m_arena.SpaceAllocated(); }
    std::uint64_t spaceUsed() const noexcept { return m_arena.SpaceUsed(); }
    std::size_t initialBlockSize() const noexcept { return m_block.size(); }

private:
    static google::protobuf::ArenaOptions makeOptions(std::vector<char> &block) noexcept
    {
        google::protobuf::ArenaOptions opts;
        opts.initial_block = block.data();
        opts.initial_block_size = block.size();
        opts.start_block_size = block.size();
        opts.max_block_size = 1024u * 1024u;
        return opts;
    }

    std::vector<char> m_block;
    google::protobuf::Arena m_arena;
};

// RAII scope guard that resets an ArenaBuffer on exit so every RPC call reclaims
// transient message storage automatically.
class ScopedArena {
public:
    explicit ScopedArena(ArenaBuffer &buffer) noexcept
        : m_buffer(buffer)
    {
    }

    ~ScopedArena() noexcept { m_buffer.reset(); }

    ScopedArena(const ScopedArena &) = delete;
    ScopedArena &operator=(const ScopedArena &) = delete;
    ScopedArena(ScopedArena &&) = delete;
    ScopedArena &operator=(ScopedArena &&) = delete;

    google::protobuf::Arena &arena() noexcept { return m_buffer.arena(); }

    template <typename T, typename... Args>
    T *create(Args &&...args)
    {
        return m_buffer.create<T>(std::forward<Args>(args)...);
    }

    std::uint64_t spaceUsed() const noexcept { return m_buffer.spaceUsed(); }
    std::uint64_t spaceAllocated() const noexcept { return m_buffer.spaceAllocated(); }

private:
    ArenaBuffer &m_buffer;
};

} // namespace castor::contracts
