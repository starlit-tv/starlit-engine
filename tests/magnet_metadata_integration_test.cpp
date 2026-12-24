#include "test_support.hpp"

#include "nuvio_engine/nuvio_engine.h"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/write.hpp>
#include <libtorrent/hasher.hpp>
#include <libtorrent/hex.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>

namespace {

namespace asio = boost::asio;
using asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto timeout = 8s;

lt::sha1_hash info_hash(const std::string& info) {
    return lt::hasher(lt::span<char const>(info.data(), info.size())).final();
}

std::string info_dictionary(const std::string& file) {
    return "d6:lengthi1e4:name" + std::to_string(file.size()) + ":" + file +
        "12:piece lengthi16384e6:pieces20:123456789012345678907:privatei1ee";
}

template <typename Callback>
void eventually(Callback&& callback, const char* message) {
    const auto deadline = Clock::now() + timeout;
    do {
        if (callback()) {
            return;
        }
        std::this_thread::sleep_for(5ms);
    } while (Clock::now() < deadline);
    throw std::runtime_error(message);
}

class MetadataPeer {
public:
    explicit MetadataPeer(const std::string& info)
        : info_(info),
          hash_(info_hash(info)),
          listener_(io_, {asio::ip::address_v4::loopback(), 0}),
          socket_(io_) {
        listener_.non_blocking(true);
    }

    [[nodiscard]] std::string magnet() const {
        return "magnet:?xt=urn:btih:" + lt::aux::to_hex(hash_);
    }

    [[nodiscard]] std::string direct_magnet() const {
        return magnet() + "&x.pe=127.0.0.1:" + std::to_string(listener_.local_endpoint().port());
    }

    void await_metadata_request() {
        eventually([&] {
            boost::system::error_code error;
            listener_.accept(socket_, error);
            return transferred(error);
        }, "engine did not connect to the metadata peer");
        socket_.non_blocking(true);

        const auto hello = read(68);
        NUVIO_EXPECT_EQ(hello.substr(28, 20), std::string(hash_.data(), 20));
        const std::string extension_flag("\x00\x00\x00\x00\x00\x10\x00\x00", 8);
        send("\x13" "BitTorrent protocol" + extension_flag + std::string(hash_.data(), 20) +
            "-SLTEST-000000000001");
        extended_message(0, "d1:md11:ut_metadatai1ee13:metadata_sizei" +
            std::to_string(info_.size()) + "ee");
        const auto deadline = Clock::now() + timeout;
        do {
            const auto header = read(4);
            std::size_t length = 0;
            for (const auto byte : header) {
                length = (length << 8) | static_cast<unsigned char>(byte);
            }
            NUVIO_EXPECT_TRUE(length <= 65536);
            const auto body = read(length);
            if (body.starts_with("\x14\x01")) {
                NUVIO_EXPECT_EQ(body.substr(2), std::string("d8:msg_typei0e5:piecei0ee"));
                return;
            }
        } while (Clock::now() < deadline);
        throw std::runtime_error("engine did not request the metadata piece");
    }

    void send_metadata() {
        extended_message(2, "d8:msg_typei1e5:piecei0e10:total_sizei" +
            std::to_string(info_.size()) + "ee" + info_);
    }

private:
    static bool transferred(const boost::system::error_code& error) {
        if (error == asio::error::would_block || error == asio::error::try_again) {
            return false;
        }
        if (error) {
            throw boost::system::system_error(error);
        }
        return true;
    }

    std::string read(const std::size_t length) {
        std::string bytes(length, '\0');
        std::size_t offset = 0;
        eventually([&] {
            if (offset != length) {
                boost::system::error_code error;
                offset += socket_.read_some(asio::buffer(bytes.data() + offset, length - offset), error);
                static_cast<void>(transferred(error));
            }
            return offset == length;
        }, "timed out reading the peer wire message");
        return bytes;
    }

    void send(const std::string& bytes) {
        asio::write(socket_, asio::buffer(bytes));
    }

    void extended_message(const char extension, const std::string& payload) {
        const auto length = payload.size() + 2;
        const char header[] = {
            static_cast<char>(length >> 24), static_cast<char>(length >> 16),
            static_cast<char>(length >> 8), static_cast<char>(length), 20, extension,
        };
        send(std::string(header, sizeof(header)) + payload);
    }

    std::string info_;
    lt::sha1_hash hash_;
    asio::io_context io_;
    tcp::acceptor listener_;
    tcp::socket socket_;
};

// Answers BEP 15 connect and announce requests, and never the stop event.
class UdpTracker {
public:
    UdpTracker() : socket_(io_, {asio::ip::address_v4::loopback(), 0}) {
        socket_.non_blocking(true);
    }

    [[nodiscard]] std::string url() const {
        return "udp://127.0.0.1:" + std::to_string(socket_.local_endpoint().port()) + "/announce";
    }

    // Returns the event of the next announce: 2 is "started", 3 is "stopped".
    int await_announce() {
        int event = -1;
        eventually([&] {
            std::array<char, 2048> packet{};
            asio::ip::udp::endpoint sender;
            boost::system::error_code error;
            const auto size = socket_.receive_from(asio::buffer(packet), sender, 0, error);
            if (error || size < 16) {
                return false;
            }
            const std::string transaction(packet.data() + 12, 4);
            const auto action = packet[11];
            if (action == 0) {
                reply(std::string(4, '\0') + transaction + "connect!", sender);
                return false;
            }
            event = packet[83];
            if (event != 3) {
                // Interval 1800, no leechers, one seed, no peers.
                const std::string body("\0\0\x07\x08\0\0\0\0\0\0\0\x01", 12);
                reply(std::string("\0\0\0\x01", 4) + transaction + body, sender);
            }
            return true;
        }, "the tracker was not announced to");
        return event;
    }

private:
    void reply(const std::string& bytes, const asio::ip::udp::endpoint& receiver) {
        socket_.send_to(asio::buffer(bytes), receiver);
    }

    asio::io_context io_;
    asio::ip::udp::socket socket_;
};

class TestEngine {
public:
    TestEngine()
        : directory_(std::filesystem::temp_directory_path() /
              ("nuvio-metadata-test-" + std::to_string(Clock::now().time_since_epoch().count()))) {
        const auto data = (directory_ / "data").string();
        const auto cache = (directory_ / "cache").string();
        nuvio_engine_config config{};
        nuvio_engine_config_init(&config);
        config.data_directory = data.c_str();
        config.cache_directory = cache.c_str();
        config.storage_mode = NUVIO_ENGINE_STORAGE_MEMORY;
        nuvio_engine* handle = nullptr;
        NUVIO_EXPECT_EQ(nuvio_engine_create(&config, &handle), NUVIO_ENGINE_STATUS_OK);
        engine_.reset(handle);
    }

    ~TestEngine() {
        engine_.reset();
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    void await_tracker_reply() {
        eventually([&] {
            nuvio_engine_stats stats{};
            nuvio_engine_stats_init(&stats);
            return nuvio_engine_get_stats(engine_.get(), &stats) == NUVIO_ENGINE_STATUS_OK &&
                stats.tracker_reply_events != 0;
        }, "the tracker reply was not processed");
    }

    void close() {
        engine_.reset();
    }

    std::uint64_t add(const std::string& magnet_or_data) {
        nuvio_engine_torrent_request request{};
        nuvio_engine_torrent_request_init(&request);
        if (magnet_or_data.starts_with("magnet:")) {
            request.magnet_uri = magnet_or_data.c_str();
        } else {
            request.source_type = NUVIO_ENGINE_TORRENT_SOURCE_DATA;
            request.torrent_data = reinterpret_cast<const std::uint8_t*>(magnet_or_data.data());
            request.torrent_data_size = magnet_or_data.size();
        }
        std::uint64_t id = 0;
        NUVIO_EXPECT_EQ(nuvio_engine_add_torrent(engine_.get(), &request, &id), NUVIO_ENGINE_STATUS_OK);
        return id;
    }

    void await(const nuvio_engine_event_type type, std::unordered_set<std::uint64_t> requests) {
        eventually([&] {
            nuvio_engine_event event{};
            nuvio_engine_event_init(&event);
            while (nuvio_engine_poll_event(engine_.get(), &event) == NUVIO_ENGINE_STATUS_OK) {
                if (requests.contains(event.request_id) && event.type == NUVIO_ENGINE_EVENT_TORRENT_ERROR) {
                    throw std::runtime_error(event.message);
                }
                if (event.type == type) {
                    requests.erase(event.request_id);
                }
                if (requests.empty()) {
                    return true;
                }
            }
            return false;
        }, "timed out waiting for a torrent event");
    }

    void check_file_count(const std::string& magnet) const {
        const auto id = magnet.substr(std::string("magnet:?xt=urn:btih:").size());
        std::size_t count = 0;
        NUVIO_EXPECT_EQ(nuvio_engine_get_file_count(engine_.get(), id.c_str(), &count), NUVIO_ENGINE_STATUS_OK);
        NUVIO_EXPECT_EQ(count, std::size_t(1));
    }

private:
    std::filesystem::path directory_;
    std::unique_ptr<nuvio_engine, decltype(&nuvio_engine_destroy)> engine_{nullptr, &nuvio_engine_destroy};
};

}

NUVIO_TEST("cold metadata remains active alongside another torrent and reaches every add request") {
    TestEngine engine;
    MetadataPeer peer(info_dictionary("first.mp4"));
    const auto first = engine.add(peer.direct_magnet());
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_ADDED, {first});
    peer.await_metadata_request();
    const auto duplicate = engine.add(peer.magnet());
    const auto independent = engine.add("d4:info" + info_dictionary("second.mp4") + "e");
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_ADDED, {duplicate, independent});
    peer.send_metadata();
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_METADATA_READY, {first, duplicate, independent});
    engine.check_file_count(peer.magnet());
}

NUVIO_TEST("a second magnet supplies direct peers to an already pending metadata request") {
    TestEngine engine;
    MetadataPeer peer(info_dictionary("retry.mp4"));
    const auto first = engine.add(peer.magnet());
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_ADDED, {first});
    const auto second = engine.add(peer.direct_magnet());
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_ADDED, {second});
    peer.await_metadata_request();
    peer.send_metadata();
    engine.await(NUVIO_ENGINE_EVENT_TORRENT_METADATA_READY, {first, second});
    engine.check_file_count(peer.magnet());
}

NUVIO_TEST("closing tells UDP trackers to stop without waiting for a reply that cannot arrive") {
    TestEngine engine;
    UdpTracker tracker;
    const auto info = info_dictionary("tracked.mp4");
    engine.add("magnet:?xt=urn:btih:" + lt::aux::to_hex(info_hash(info)) + "&tr=" + tracker.url());
    NUVIO_EXPECT_EQ(tracker.await_announce(), 2);
    engine.await_tracker_reply();
    const auto started = Clock::now();
    engine.close();
    const auto elapsed = Clock::now() - started;
    NUVIO_EXPECT_EQ(tracker.await_announce(), 3);
    NUVIO_EXPECT_TRUE(elapsed < 1500ms);
}
