#include "nuvio_engine/nuvio_engine.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace std::chrono_literals;

void require_ok(nuvio_engine_status status) {
    if (status != NUVIO_ENGINE_STATUS_OK) {
        throw std::runtime_error(nuvio_engine_status_message(status));
    }
}

nuvio_engine_event await_event(nuvio_engine* engine, uint32_t type, uint64_t request) {
    auto deadline = std::chrono::steady_clock::now() + 30s;
    while (std::chrono::steady_clock::now() < deadline) {
        nuvio_engine_event event;
        nuvio_engine_event_init(&event);
        const auto status = nuvio_engine_poll_event(engine, &event);
        if (status == NUVIO_ENGINE_STATUS_NO_EVENT) {
            std::this_thread::sleep_for(5ms);
            continue;
        }
        require_ok(status);
        if (event.request_id != request) {
            continue;
        }
        if (event.type == NUVIO_ENGINE_EVENT_TORRENT_ERROR) {
            throw std::runtime_error(event.message);
        }
        if (event.type == type) {
            return event;
        }
    }
    throw std::runtime_error("engine event timed out");
}

std::string prepare(nuvio_engine* engine, const std::string& path, uint32_t flags) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot open test torrent");
    }
    const std::vector<uint8_t> bytes{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    nuvio_engine_torrent_request add;
    nuvio_engine_torrent_request_init(&add);
    add.source_type = NUVIO_ENGINE_TORRENT_SOURCE_DATA;
    add.torrent_data = bytes.data();
    add.torrent_data_size = bytes.size();
    uint64_t request = 0;
    require_ok(nuvio_engine_add_torrent(engine, &add, &request));
    const auto metadata = await_event(engine, NUVIO_ENGINE_EVENT_TORRENT_METADATA_READY, request);
    nuvio_engine_stream_request stream;
    nuvio_engine_stream_request_init(&stream);
    stream.torrent_id = metadata.torrent_id;
    stream.file_index = 0;
#ifdef STARLIT_BENCHMARK_UPSTREAM
    // Nuvio 0.1.7 exposes only its original playback policy.
    if (flags != 0) {
        throw std::invalid_argument("upstream supports playback only");
    }
#else
    stream.flags = flags;
#endif
    require_ok(nuvio_engine_prepare_stream(engine, &stream, &request));
    return await_event(engine, NUVIO_ENGINE_EVENT_STREAM_PREPARED, request).stream_url;
}
}

int main(int argc, char** argv) {
    if (argc != 5) {
        std::cerr << "usage: starlit_benchmark_driver TORRENT DATA_DIR memory|disk playback|verified|download\n";
        return 2;
    }
    try {
        const std::string storage(argv[3]);
        const std::string mode(argv[4]);
        if ((storage != "memory" && storage != "disk") ||
            (mode != "playback" && mode != "verified" && mode != "download")) {
            throw std::invalid_argument("invalid benchmark mode");
        }
        const auto root = std::filesystem::path(argv[2]);
        const auto data = (root / "data").string();
        const auto cache = (root / "cache").string();
        std::filesystem::create_directories(data);
        std::filesystem::create_directories(cache);
        nuvio_engine_config config;
        nuvio_engine_config_init(&config);
        config.data_directory = data.c_str();
        config.cache_directory = cache.c_str();
        config.upload_mode = NUVIO_ENGINE_UPLOAD_DISABLED;
        config.torrent_profile = NUVIO_ENGINE_TORRENT_PROFILE_BALANCED;
        config.storage_mode = storage == "memory" ? NUVIO_ENGINE_STORAGE_MEMORY : NUVIO_ENGINE_STORAGE_DISK;
        config.memory_storage_capacity_bytes = 256ULL * 1024 * 1024;
        config.disk_cache_capacity_bytes = 256ULL * 1024 * 1024;
        // Keep the memory storage comparison within the same nominal 256 MiB budget.
        // The extra verified-piece cache is deliberately disabled in memory mode.
        config.memory_cache_capacity_bytes = storage == "memory" ? 0 : 64ULL * 1024 * 1024;
        nuvio_engine* raw = nullptr;
        require_ok(nuvio_engine_create(&config, &raw));
        std::unique_ptr<nuvio_engine, decltype(&nuvio_engine_destroy)> engine(raw, nuvio_engine_destroy);
#ifdef STARLIT_BENCHMARK_UPSTREAM
        if (mode != "playback") {
            throw std::invalid_argument("upstream supports playback only");
        }
        constexpr uint32_t flags = 0;
#else
        const uint32_t flags = mode == "download" ? NUVIO_ENGINE_STREAM_FLAG_BULK :
            mode == "verified" ? NUVIO_ENGINE_STREAM_FLAG_VERIFIED_ONLY : 0U;
#endif
        std::cout << "READY " << prepare(engine.get(), argv[1], flags) << std::endl;
        std::string stop;
        std::getline(std::cin, stop);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
