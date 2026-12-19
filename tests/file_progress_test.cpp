#include "test_support.hpp"

#include "torrent/file_progress.hpp"

#include <limits>
#include <vector>

using nuvio::torrent::file_progress;

namespace {
void expect_progress(const nuvio::torrent::FileProgress progress, std::uint64_t contiguous,
                     std::uint64_t verified) {
    NUVIO_EXPECT_EQ(progress.contiguous_ready_bytes, contiguous);
    NUVIO_EXPECT_EQ(progress.verified_file_bytes, verified);
}
}

NUVIO_TEST("file progress clips edge pieces and stops the contiguous total at a hole") {
    const std::vector<char> packed{static_cast<char>(0b10110000)};
    expect_progress(file_progress(3, 47, 16, packed, 4, false), 13, 31);
}

NUVIO_TEST("file progress clips both ends when the selected file is in one piece") {
    const std::vector<char> packed{static_cast<char>(0b01000000)};
    expect_progress(file_progress(19, 5, 16, packed, 2, false), 5, 5);
    expect_progress(file_progress(3, 5, 16, packed, 2, false), 0, 0);
}

NUVIO_TEST("file progress ignores absent bits and padding in a shorter snapshot") {
    const std::vector<char> packed{static_cast<char>(0xff)};
    expect_progress(file_progress(3, 47, 16, packed, 3, false), 45, 45);
    expect_progress(file_progress(64, 16, 16, packed, 3, false), 0, 0);
    expect_progress(file_progress(0, 16, 16, {}, 1, false), 0, 0);
}

NUVIO_TEST("counts selected progress in network bit order across packed-word boundaries") {
    std::vector<char> packed(19, 0);
    for (unsigned piece = 3; piece < 146; ++piece) {
        if (piece == 73 || piece == 145) {
            continue;
        }
        auto& byte = packed[piece / 8];
        byte = static_cast<char>(static_cast<std::uint8_t>(byte) | (0x80U >> (piece % 8)));
    }
    const auto offset = 3 * 16 + 5;
    const auto length = 146 * 16 - 3 - offset;
    expect_progress(file_progress(offset, length, 16, packed, 146, false), 1115, 2251);
}

NUVIO_TEST("file progress uses the given file extent for seeding and rejects overflow") {
    expect_progress(file_progress(17, 200, 16, {}, 0, true), 200, 200);
    expect_progress(file_progress(0, 200, 0, {}, 0, true), 0, 0);
    expect_progress(file_progress(std::numeric_limits<std::uint64_t>::max() - 3, 5, 16, {}, 0, true),
        0, 0);
}
