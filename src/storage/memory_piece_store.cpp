#include "storage/memory_piece_store.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace nuvio::storage {

std::shared_ptr<MemoryPieceStore::Torrent> MemoryPieceStore::attach(const std::string& key) {
    auto torrent = std::make_shared<Torrent>(key);
    std::lock_guard lock(mutex_);
    torrents_[key] = torrent;
    return torrent;
}

void MemoryPieceStore::detach(const std::shared_ptr<Torrent>& torrent) {
    if (!torrent) {
        return;
    }
    std::lock_guard lock(mutex_);
    while (!torrent->pieces_.empty()) {
        erase_locked(*torrent, torrent->pieces_.begin()->first);
    }
    const auto registered = torrents_.find(torrent->key_);
    if (registered != torrents_.end()) {
        const auto current = registered->second.lock();
        if (!current || current == torrent) {
            torrents_.erase(registered);
        }
    }
}

bool MemoryPieceStore::write(
    Torrent& torrent,
    const std::uint32_t piece,
    const std::uint32_t piece_size,
    const std::uint32_t offset,
    const std::span<const char> data
) {
    if (offset > piece_size || data.size() > piece_size - offset) {
        return false;
    }
    std::lock_guard lock(mutex_);
    auto entry = torrent.pieces_.find(piece);
    if (entry == torrent.pieces_.end()) {
        // Allocate before inserting so a failed allocation cannot leave a null piece.
        entry = torrent.pieces_.emplace(piece, Torrent::Entry{
            std::make_shared<std::vector<char>>(piece_size), std::nullopt
        }).first;
        used_bytes_ += piece_size;
        ++stored_pieces_;
    } else if (entry->second.buffer->size() != piece_size) {
        return false;
    }
    auto& stored = entry->second;
    if (!data.empty()) {
        if (stored.buffer.use_count() > 1) {
            stored.buffer = std::make_shared<std::vector<char>>(*stored.buffer);
        }
        stored.digest.reset();
        std::memcpy(stored.buffer->data() + offset, data.data(), data.size());
    }
    return true;
}

bool MemoryPieceStore::read(
    const Torrent& torrent,
    const std::uint32_t piece,
    const std::uint32_t offset,
    const std::span<char> destination
) const {
    std::lock_guard lock(mutex_);
    const auto found = torrent.pieces_.find(piece);
    if (found == torrent.pieces_.end()) {
        return false;
    }
    const auto& buffer = *found->second.buffer;
    if (offset > buffer.size() || destination.size() > buffer.size() - offset) {
        return false;
    }
    if (!destination.empty()) {
        std::memcpy(destination.data(), buffer.data() + offset, destination.size());
    }
    return true;
}

MemoryPieceStore::Piece MemoryPieceStore::piece(
    const Torrent& torrent,
    const std::uint32_t piece
) const {
    std::lock_guard lock(mutex_);
    const auto found = torrent.pieces_.find(piece);
    if (found == torrent.pieces_.end()) {
        return {};
    }
    return found->second.buffer;
}

void MemoryPieceStore::remember_sha1(
    Torrent& torrent, const std::uint32_t piece, const Piece& snapshot,
    const std::span<const char, 20> digest
) {
    std::lock_guard lock(mutex_);
    const auto found = torrent.pieces_.find(piece);
    if (snapshot && found != torrent.pieces_.end() && found->second.buffer == snapshot) {
        auto& stored = found->second.digest.emplace();
        std::ranges::copy(digest, stored.begin());
    }
}

MemoryPieceStore::Piece MemoryPieceStore::verified_piece(
    const std::string& key, const std::uint32_t piece,
    const std::span<const char, 20> expected
) const {
    std::lock_guard lock(mutex_);
    const auto registered = torrents_.find(key);
    const auto torrent = registered == torrents_.end() ? nullptr : registered->second.lock();
    if (!torrent) {
        return {};
    }
    const auto found = torrent->pieces_.find(piece);
    if (found == torrent->pieces_.end() || !found->second.digest ||
        !std::ranges::equal(*found->second.digest, expected)) {
        return {};
    }
    return found->second.buffer;
}

std::vector<MemoryPieceStore::Piece> MemoryPieceStore::verified_run(
    const std::string& key, const std::uint32_t first,
    const std::span<const Sha1> expected
) const {
    std::vector<Piece> result;
    std::lock_guard lock(mutex_);
    const auto registered = torrents_.find(key);
    const auto torrent = registered == torrents_.end() ? nullptr : registered->second.lock();
    if (!torrent) {
        return result;
    }
    result.reserve(expected.size());
    for (std::size_t offset = 0; offset < expected.size(); ++offset) {
        if (offset > std::numeric_limits<std::uint32_t>::max() - first) {
            break;
        }
        const auto found = torrent->pieces_.find(first + static_cast<std::uint32_t>(offset));
        if (found == torrent->pieces_.end() || !found->second.digest ||
            *found->second.digest != expected[offset]) {
            break;
        }
        result.push_back(found->second.buffer);
    }
    return result;
}

void MemoryPieceStore::erase(Torrent& torrent, const std::uint32_t piece) {
    std::lock_guard lock(mutex_);
    erase_locked(torrent, piece);
}

void MemoryPieceStore::release(const std::string& key, const std::uint32_t piece) {
    std::lock_guard lock(mutex_);
    const auto registered = torrents_.find(key);
    if (registered == torrents_.end()) {
        return;
    }
    if (const auto torrent = registered->second.lock()) {
        erase_locked(*torrent, piece);
    }
}

std::uint64_t MemoryPieceStore::used_bytes() const {
    std::lock_guard lock(mutex_);
    return used_bytes_;
}

std::uint64_t MemoryPieceStore::stored_pieces() const {
    std::lock_guard lock(mutex_);
    return stored_pieces_;
}

void MemoryPieceStore::erase_locked(Torrent& torrent, const std::uint32_t piece) {
    const auto found = torrent.pieces_.find(piece);
    if (found == torrent.pieces_.end()) {
        return;
    }
    used_bytes_ -= found->second.buffer->size();
    --stored_pieces_;
    torrent.pieces_.erase(found);
}

}
