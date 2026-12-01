#ifndef NUVIO_ENGINE_VERIFIED_MEMORY_READER_HPP
#define NUVIO_ENGINE_VERIFIED_MEMORY_READER_HPP

#include "cache/verified_piece_cache.hpp"
#include "storage/memory_piece_store.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <utility>
#include <span>
#include <vector>

#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>

namespace nuvio::torrent {

inline constexpr std::uint32_t verified_read_batch_bytes = 1024 * 1024;

// At most 1 MiB total and sixteen pieces including the current piece.
// A batch contains ready snapshots only; a cache miss never waits on the batch.
// Pieces of 1 MiB or more and bulk downloads keep individual cursor updates.
inline std::uint32_t verified_read_following_limit(
    const std::uint32_t piece_size, const std::uint32_t remaining
) {
    constexpr std::uint32_t max_pieces = 16;
    if (piece_size == 0 || piece_size >= verified_read_batch_bytes) {
        return 0;
    }
    return std::min(remaining, std::min(max_pieces, verified_read_batch_bytes / piece_size) - 1);
}

// The disk backend computed this digest over an immutable snapshot. The
// caller must also establish possession through libtorrent. V2 and hybrid
// torrents retain the existing native verified read path.
inline cache::VerifiedPiece read_verified_memory_piece(
    const std::shared_ptr<storage::MemoryPieceStore>& store,
    const cache::PieceCacheKey& key, const lt::torrent_info& metadata
) {
    if (!store || !metadata.info_hashes().has_v1() ||
        metadata.info_hashes().has_v2() ||
        key.piece >= static_cast<std::uint32_t>(metadata.num_pieces())) {
        return {};
    }
    const auto index = lt::piece_index_t(static_cast<int>(key.piece));
    const auto expected = metadata.hash_for_piece(index);
    auto snapshot = store->verified_piece(key.torrent_id, key.piece,
        std::span<const char, 20>(expected.data(), 20));
    if (!snapshot || snapshot->size() != static_cast<std::size_t>(metadata.piece_size(index))) {
        return {};
    }
    const auto* bytes = snapshot->data();
    const auto size = snapshot->size();
    return {std::shared_ptr<const char>(std::move(snapshot), bytes), size};
}

// Query possession once, and retain only consecutive verified snapshots.
// Return in reverse order so the HTTP reader can pop the next piece.
inline std::vector<cache::VerifiedPiece> read_verified_memory_following(
    const std::shared_ptr<storage::MemoryPieceStore>& store,
    const cache::PieceCacheKey& key, const lt::torrent_info& metadata,
    const lt::torrent_handle& handle, const std::uint32_t limit
) {
    std::vector<cache::VerifiedPiece> result;
    try {
        const auto count = static_cast<std::uint32_t>(metadata.num_pieces());
        if (!store || !metadata.info_hashes().has_v1() || metadata.info_hashes().has_v2() ||
            key.piece >= count || limit == 0) {
            return result;
        }
        const auto status = handle.status(lt::torrent_handle::query_pieces);
        const auto following = std::min(limit, count - key.piece - 1);
        std::vector<storage::MemoryPieceStore::Sha1> digests;
        digests.reserve(following);
        for (std::uint32_t i = 1; i <= following; ++i) {
            const auto piece = key.piece + i;
            const auto index = lt::piece_index_t(static_cast<int>(piece));
            if (!status.is_seeding &&
                (index >= status.pieces.end_index() || !status.pieces[index])) {
                break;
            }
            const auto hash = metadata.hash_for_piece(index);
            auto& digest = digests.emplace_back();
            std::ranges::copy(std::span<const char, 20>(hash.data(), 20), digest.begin());
        }
        auto snapshots = store->verified_run(key.torrent_id, key.piece + 1, digests);
        result.reserve(snapshots.size());
        for (std::size_t i = 0; i < snapshots.size(); ++i) {
            auto& snapshot = snapshots[i];
            const auto index = lt::piece_index_t(static_cast<int>(key.piece + 1 + i));
            if (!snapshot || snapshot->size() != static_cast<std::size_t>(metadata.piece_size(index))) {
                break;
            }
            const auto* bytes = snapshot->data();
            const auto size = snapshot->size();
            result.emplace_back(std::shared_ptr<const char>(std::move(snapshot), bytes), size);
        }
    } catch (const std::exception&) {
        // Optional batching can fail during removal or storage pressure.
        // Fall back to the individually validated read path.
        return {};
    }
    std::ranges::reverse(result);
    return result;
}

}

#endif
