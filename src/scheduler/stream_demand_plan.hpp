#ifndef NUVIO_ENGINE_STREAM_DEMAND_PLAN_HPP
#define NUVIO_ENGINE_STREAM_DEMAND_PLAN_HPP

#include "nuvio_engine/byte_range.hpp"
#include "nuvio_engine/piece_scheduler.hpp"

#include <cstdint>
#include <vector>

namespace nuvio::scheduler {

enum class DemandKind : std::uint8_t {
    reader,
    // A live reader serving ready data still owns a moving read-ahead cursor,
    // but must not displace a reader that is actually blocked.
    ready_reader,
    anchor,
    prefetch,
};

// Position and startup state belong to an individual HTTP reader, not its
// currently requested piece. A newly opened range starts with a new cursor.
struct ReaderCursor {
    http::ByteRange range;
    bool progressed = false;

    void advance(http::ByteRange next) noexcept {
        progressed |= next.start > range.start;
        range = next;
    }

    [[nodiscard]] bool cold(bool has_data) const noexcept {
        return !progressed && !has_data;
    }

    [[nodiscard]] bool cold(
        bool has_verified_piece, bool has_partial_data, bool requires_verified
    ) const noexcept {
        return cold(has_verified_piece || (!requires_verified && has_partial_data));
    }
};

struct StreamDemand {
    std::uint64_t id;
    std::uint64_t file_offset;
    std::uint64_t file_size;
    std::uint32_t piece_size;
    http::ByteRange range;
    DemandKind kind = DemandKind::reader;
    bool cold = false;
    bool requires_verified = false;
};

struct StreamWindow {
    std::uint64_t critical_bytes;
    std::uint32_t critical_piece_limit;
    std::uint64_t playback_bytes;
    std::uint64_t readahead_bytes;
    std::uint64_t tail_bytes;
    // Small pieces need enough contiguous urgent bytes to keep the peer
    // pipeline occupied, but the number of deadlines must remain bounded.
    std::uint64_t small_piece_critical_bytes = 0;
    std::uint32_t small_piece_limit = 0;
};

struct StreamDemandPlan {
    std::uint64_t focused_demand_id = 0;
    std::vector<PiecePriority> pieces;
    std::vector<std::uint32_t> deadline_order;
    bool cold = false;
};

// Deadlines removed by the next schedule must be cleared before priorities
// are reapplied, because libtorrent resets a retired piece to low priority.
[[nodiscard]] std::vector<std::uint32_t> retired_piece_deadlines(
    const std::vector<std::uint32_t>& previous,
    const std::vector<std::uint32_t>& next
);

[[nodiscard]] StreamDemandPlan build_stream_demand_plan(
    std::vector<StreamDemand> demands,
    const StreamWindow& window
);

}

#endif
