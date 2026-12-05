#include "test_support.hpp"
#include "scheduler/peer_request_window.hpp"

#include <limits>

using nuvio::scheduler::playback_peer_queue_limit;

namespace {
constexpr int mib = 1024 * 1024;
constexpr int block = 16 * 1024;
constexpr int unlimited = std::numeric_limits<int>::max();
}

NUVIO_TEST("stable slow playback peers have a short FIFO request window") {
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 20, 15, 5), 23);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib / 8, block, 64, 20, 80, 5), 8);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 20, 150, 50), 32);
}

NUVIO_TEST("playback request window preserves fast and uncertain peer pipelines") {
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(4 * mib, block, 64, 20, 5, 2), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 7, 5, 2), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 20, 400, 80), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 16, 20, 15, 5), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(0, block, 64, 20, 15, 5), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, 0, 64, 20, 15, 5), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 20, -1, 5), unlimited);
    NUVIO_EXPECT_EQ(playback_peer_queue_limit(mib, block, 64, 20,
        std::numeric_limits<int>::max(), std::numeric_limits<int>::max()), unlimited);
}
