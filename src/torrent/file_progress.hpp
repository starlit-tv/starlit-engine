#ifndef NUVIO_ENGINE_FILE_PROGRESS_HPP
#define NUVIO_ENGINE_FILE_PROGRESS_HPP

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace nuvio::torrent {

struct FileProgress {
    std::uint64_t contiguous_ready_bytes = 0;
    std::uint64_t verified_file_bytes = 0;
};

namespace file_progress_detail {

struct ReadyBits {
    std::uint64_t total = 0;
    std::uint64_t prefix = 0;
    bool contiguous = true;

    void append(unsigned present, unsigned leading, unsigned width) {
        total += present;
        if (contiguous) {
            prefix += leading;
            contiguous = leading == width;
        }
    }
};

inline std::uint8_t read_byte(std::span<const char> packed, std::uint64_t byte) {
    return static_cast<std::uint8_t>(packed[static_cast<std::size_t>(byte)]);
}

inline bool ready(std::span<const char> packed, std::uint64_t index) {
    return (read_byte(packed, index / 8) & (0x80U >> (index % 8))) != 0;
}

inline unsigned leading_word(std::span<const char> packed, std::uint64_t first_byte) {
    unsigned result = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const auto leading = static_cast<unsigned>(std::countl_one(read_byte(packed, first_byte + i)));
        result += leading;
        if (leading < 8) {
            break;
        }
    }
    return result;
}

inline ReadyBits count(std::span<const char> packed, std::uint64_t first, std::uint64_t end) {
    ReadyBits result{};
    while (first < end && first % 8 != 0) {
        const auto bit = static_cast<unsigned>(ready(packed, first++));
        result.append(bit, bit, 1);
    }
    while (end - first >= 64) {
        const auto byte = first / 8;
        std::uint64_t word;
        std::memcpy(&word, packed.data() + static_cast<std::size_t>(byte), sizeof(word));
        const auto leading = !result.contiguous ? 0U
            : word == std::numeric_limits<std::uint64_t>::max() ? 64U : leading_word(packed, byte);
        result.append(static_cast<unsigned>(std::popcount(word)), leading, 64);
        first += 64;
    }
    while (end - first >= 8) {
        const auto byte = read_byte(packed, first / 8);
        const auto leading = result.contiguous ? static_cast<unsigned>(std::countl_one(byte)) : 0U;
        result.append(static_cast<unsigned>(std::popcount(byte)), leading, 8);
        first += 8;
    }
    while (first < end) {
        const auto bit = static_cast<unsigned>(ready(packed, first++));
        result.append(bit, bit, 1);
    }
    return result;
}

}

// The snapshot is a big-endian bitfield: the most significant bit denotes
// the first piece of each byte. Missing trailing bits are not ready.
inline FileProgress file_progress(
    std::uint64_t file_offset,
    std::uint64_t file_size,
    std::uint64_t piece_bytes,
    std::span<const char> packed,
    std::uint64_t available_pieces,
    bool seeding
) {
    if (piece_bytes == 0 || file_size == 0 ||
        file_size > std::numeric_limits<std::uint64_t>::max() - file_offset) {
        return {};
    }
    if (seeding) {
        return {file_size, file_size};
    }
    if (available_pieces / 8 + (available_pieces % 8 != 0) > packed.size()) {
        return {};
    }

    const auto last_byte = file_offset + file_size - 1;
    const auto first_piece = file_offset / piece_bytes;
    const auto last_piece = last_byte / piece_bytes;
    const auto end = std::min(last_piece + 1, available_pieces);
    if (first_piece >= end) {
        return {};
    }
    using namespace file_progress_detail;
    if (first_piece == last_piece) {
        return ready(packed, first_piece) ? FileProgress{file_size, file_size} : FileProgress{};
    }
    const auto pieces = count(packed, first_piece, end);
    const auto start_padding = file_offset % piece_bytes;
    const auto first_ready = ready(packed, first_piece);
    const auto last_ready = last_piece < end && ready(packed, last_piece);
    // Accumulate clipped edge pieces separately from the whole pieces.
    const auto interior = pieces.total - first_ready - last_ready;
    const auto verified = interior * piece_bytes
        + (first_ready ? piece_bytes - start_padding : 0)
        + (last_ready ? last_byte % piece_bytes + 1 : 0);
    const auto contiguous = pieces.prefix == 0 ? 0
        : pieces.prefix == last_piece - first_piece + 1 ? file_size
        : pieces.prefix * piece_bytes - start_padding;
    return {contiguous, verified};
}

}

#endif
