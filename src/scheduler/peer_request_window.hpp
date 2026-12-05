#ifndef STARLIT_PEER_REQUEST_WINDOW_HPP
#define STARLIT_PEER_REQUEST_WINDOW_HPP

#include <algorithm>
#include <cstdint>
#include <limits>

namespace nuvio {
namespace scheduler {

// Limit the amount a stable playback peer can have queued ahead of a seek.
// Keep the original pipeline when measurements are missing, latency is high,
// or the negotiated request limit is already tighter.
inline int playback_peer_queue_limit(
    int rate_bytes_per_second, int block_size, int negotiated_limit,
    int samples, int mean_ms, int deviation_ms
) noexcept {
    constexpr int unlimited = (std::numeric_limits<int>::max)();
    if (rate_bytes_per_second <= 0 || block_size <= 0 ||
        negotiated_limit <= 0 || samples < 8 || mean_ms < 0 || deviation_ms < 0) {
        return unlimited;
    }
    const auto budget_ms = std::max<std::int64_t>(350,
        2LL * mean_ms + 4LL * deviation_ms);
    if (budget_ms >= 1000) {
        return unlimited;
    }
    const auto denominator = 1000LL * block_size;
    const auto blocks = (rate_bytes_per_second * budget_ms + denominator - 1) / denominator;
    const auto limit = std::max<std::int64_t>(8, blocks);
    return limit < negotiated_limit ? static_cast<int>(limit) : unlimited;
}

}
}

#endif
