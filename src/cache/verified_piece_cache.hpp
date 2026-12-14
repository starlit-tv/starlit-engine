#ifndef NUVIO_ENGINE_VERIFIED_PIECE_CACHE_HPP
#define NUVIO_ENGINE_VERIFIED_PIECE_CACHE_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nuvio::cache {

// A verified piece owns an immutable buffer independently of the cache entry.
// The native backend can retain libtorrent's completed read buffer without
// copying it; readers retain their view even after eviction or torrent removal.
class VerifiedPiece {
public:
    VerifiedPiece() = default;
    VerifiedPiece(std::shared_ptr<const char> owner, std::size_t size)
        : owner_(std::move(owner)), size_(owner_ ? size : 0) {}

    [[nodiscard]] explicit operator bool() const noexcept {
        return owner_ && size_ != 0;
    }
    [[nodiscard]] std::size_t size() const noexcept { return owner_ ? size_ : 0; }
    [[nodiscard]] std::span<const char> bytes() const noexcept {
        return {owner_.get(), size()};
    }

private:
    std::shared_ptr<const char> owner_;
    std::size_t size_ = 0;
};

struct PieceCacheKey {
    std::string torrent_id;
    std::uint32_t piece = 0;

    [[nodiscard]] bool operator==(const PieceCacheKey&) const = default;
};

struct PieceCacheKeyHash {
    [[nodiscard]] std::size_t operator()(const PieceCacheKey& key) const;
};

struct PieceCacheStats {
    std::uint64_t capacity_bytes = 0;
    std::uint64_t used_bytes = 0;
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t evictions = 0;
    std::uint64_t entries = 0;
};

class VerifiedPieceCache {
public:
    explicit VerifiedPieceCache(std::uint64_t capacity_bytes);

    [[nodiscard]] VerifiedPiece get(const PieceCacheKey& key);
    // Contiguous cached successors in reverse order for a reader to pop.
    [[nodiscard]] std::vector<VerifiedPiece> following(const PieceCacheKey& key,
        std::uint32_t limit, std::uint64_t byte_budget);
    [[nodiscard]] bool contains(const PieceCacheKey& key) const;
    void put(PieceCacheKey key, VerifiedPiece data);
    void erase_torrent(const std::string& torrent_id);
    void clear();

    [[nodiscard]] PieceCacheStats stats() const;

private:
    struct Entry {
        VerifiedPiece data;
        std::list<PieceCacheKey>::iterator recency;
    };

    VerifiedPiece touch(const Entry& entry);
    void erase(std::unordered_map<PieceCacheKey, Entry, PieceCacheKeyHash>::iterator entry);
    static void increment(std::uint64_t& counter);

    const std::uint64_t capacity_bytes_;
    std::uint64_t used_bytes_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
    std::list<PieceCacheKey> recency_;
    std::unordered_map<PieceCacheKey, Entry, PieceCacheKeyHash> entries_;
};

}

#endif
