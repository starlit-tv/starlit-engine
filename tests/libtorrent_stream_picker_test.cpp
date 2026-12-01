#include "test_support.hpp"

#include <libtorrent/bitfield.hpp>
#include <libtorrent/download_priority.hpp>
#include <libtorrent/performance_counters.hpp>
#include <libtorrent/piece_picker.hpp>

#include <vector>

NUVIO_TEST("sequential urgent picker prefers the first missing physical piece") {
    namespace lt = libtorrent;
    constexpr int piece_size = 64 * 1024;
    lt::piece_picker picker(8 * piece_size, piece_size);
    lt::typed_bitfield<lt::piece_index_t> available(8, true);
    picker.inc_refcount_all(nullptr);
    for (const int index : {5, 3, 4}) {
        picker.set_piece_priority(lt::piece_index_t(index), lt::top_priority);
    }

    lt::counters counters;
    std::vector<lt::piece_block> picked;
    picker.pick_pieces(available, picked, 1, 0, nullptr,
        lt::piece_picker::sequential, {}, 2, counters);
    NUVIO_EXPECT_EQ(picked.size(), std::size_t(1));
    NUVIO_EXPECT_EQ(picked.front().piece_index, lt::piece_index_t(3));

    // Do not block on a piece this peer does not have.
    available.clear_bit(lt::piece_index_t(3));
    picked.clear();
    picker.pick_pieces(available, picked, 1, 0, nullptr,
        lt::piece_picker::sequential, {}, 2, counters);
    NUVIO_EXPECT_EQ(picked.size(), std::size_t(1));
    NUVIO_EXPECT_EQ(picked.front().piece_index, lt::piece_index_t(4));
}
