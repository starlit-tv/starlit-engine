#include "nuvio_engine/piece_scheduler.hpp"

#include "scheduler/demand_window.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace nuvio::scheduler {
namespace {

std::uint64_t saturating_add(const std::uint64_t left, const std::uint64_t right) {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return left + right;
}

}

http::ByteRange blocking_demand_range(
    const http::ByteRange response_range,
    const std::uint64_t position,
    const std::uint64_t file_offset,
    const std::uint32_t piece_size
) {
    if (piece_size == 0) {
        throw std::invalid_argument("piece size must be greater than zero");
    }
    if (response_range.start > response_range.end ||
        position < response_range.start || position > response_range.end) {
        throw std::invalid_argument("position must intersect the response range");
    }

    const auto piece_size_64 = static_cast<std::uint64_t>(piece_size);
    const auto offset_in_piece = (
        (file_offset % piece_size_64) + (position % piece_size_64)
    ) % piece_size_64;
    const auto remaining_in_piece = piece_size_64 - offset_in_piece;
    return {
        position,
        std::min(
            saturating_add(position, remaining_in_piece - 1),
            response_range.end
        ),
    };
}

std::vector<PiecePriority> build_piece_schedule(const ScheduleRequest& request) {
    if (request.piece_size == 0) {
        throw std::invalid_argument("piece size must be greater than zero");
    }
    if (request.file_size == 0) {
        return {};
    }
    if (request.demand.start > request.demand.end || request.demand.start >= request.file_size) {
        throw std::invalid_argument("demand must intersect the selected file");
    }

    // Exclusive boundaries must represent UINT32_MAX + 1. Adjacent ranges
    // can share an edge piece, which belongs to the more urgent range.
    const auto piece_at = [&](const std::uint64_t position) {
        const auto piece = saturating_add(request.file_offset, position) / request.piece_size;
        if (piece > std::numeric_limits<std::uint32_t>::max()) {
            throw std::overflow_error("piece index exceeds 32-bit libtorrent range");
        }
        return piece;
    };
    const auto first = piece_at(request.demand.start);
    auto end = std::min(request.demand.end, request.file_size - 1);
    const auto blocking_end = piece_at(end) + 1;
    const auto advance = [&](const std::uint64_t bytes) {
        end = std::min(saturating_add(end, bytes), request.file_size - 1);
        return piece_at(end) + 1;
    };
    const auto critical_end = advance(request.critical_bytes);
    const auto playback_end = advance(request.playback_bytes);
    const auto ahead_end = advance(request.readahead_bytes);

    // A tail seek can leave metadata on both sides of the playback span.
    const auto tail_size = std::min(request.metadata_tail_bytes, request.file_size);
    const auto tail_end = tail_size ? piece_at(request.file_size - 1) + 1 : ahead_end;
    const auto tail = tail_size ? piece_at(request.file_size - tail_size) : tail_end;
    const auto ahead_stop = std::clamp(tail, playback_end, ahead_end);
    const auto prefix = std::min(first, tail);
    const auto suffix = std::max(playback_end, tail);

    std::vector<PiecePriority> schedule;
    schedule.reserve((ahead_stop - prefix) + (tail_end - suffix));
    const auto append = [&](std::uint64_t begin, std::uint64_t stop, PriorityClass priority) {
        for (auto piece = begin; piece < stop; ++piece) {
            schedule.push_back({static_cast<std::uint32_t>(piece), priority});
        }
    };
    append(first, blocking_end, PriorityClass::blocking);
    append(blocking_end, critical_end, PriorityClass::critical);
    append(critical_end, playback_end, PriorityClass::playback);
    append(prefix, first, PriorityClass::metadata_tail);
    append(suffix, tail_end, PriorityClass::metadata_tail);
    append(playback_end, ahead_stop, PriorityClass::readahead);
    return schedule;
}

}
