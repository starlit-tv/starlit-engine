#include "test_support.hpp"

#include "cache/verified_piece_cache.hpp"

#include <memory>
#include <string>
#include <vector>

namespace {

nuvio::cache::VerifiedPiece bytes(const std::string& value) {
    const auto owner = std::make_shared<const std::string>(value);
    return {std::shared_ptr<const char>(owner, owner->data()), owner->size()};
}

}

NUVIO_TEST("verified piece cache evicts least recently used data within its byte budget") {
    nuvio::cache::VerifiedPieceCache cache(8);
    cache.put({"torrent", 0}, bytes("aaaa"));
    cache.put({"torrent", 1}, bytes("bbbb"));
    NUVIO_EXPECT_TRUE(static_cast<bool>(cache.get({"torrent", 0})));
    cache.put({"torrent", 2}, bytes("cccc"));

    NUVIO_EXPECT_TRUE(static_cast<bool>(cache.get({"torrent", 0})));
    NUVIO_EXPECT_TRUE(!cache.get({"torrent", 1}));
    NUVIO_EXPECT_TRUE(static_cast<bool>(cache.get({"torrent", 2})));
    const auto stats = cache.stats();
    NUVIO_EXPECT_EQ(stats.used_bytes, std::uint64_t(8));
    NUVIO_EXPECT_EQ(stats.entries, std::uint64_t(2));
    NUVIO_EXPECT_EQ(stats.evictions, std::uint64_t(1));
}

NUVIO_TEST("verified piece cache removes one torrent without touching another") {
    nuvio::cache::VerifiedPieceCache cache(16);
    cache.put({"first", 0}, bytes("aaaa"));
    cache.put({"second", 0}, bytes("bbbb"));
    cache.erase_torrent("first");

    NUVIO_EXPECT_TRUE(!cache.get({"first", 0}));
    NUVIO_EXPECT_TRUE(static_cast<bool>(cache.get({"second", 0})));
    NUVIO_EXPECT_EQ(cache.stats().used_bytes, std::uint64_t(4));
}

NUVIO_TEST("verified piece cache refuses an entry larger than its capacity") {
    nuvio::cache::VerifiedPieceCache cache(3);
    cache.put({"torrent", 0}, bytes("four"));
    NUVIO_EXPECT_TRUE(!cache.get({"torrent", 0}));
    NUVIO_EXPECT_EQ(cache.stats().used_bytes, std::uint64_t(0));
}

NUVIO_TEST("verified buffer survives eviction and retains its original allocation") {
    nuvio::cache::VerifiedPieceCache cache(4);
    auto owner = std::make_shared<const std::string>("abcd");
    const auto* original = owner->data();
    const std::weak_ptr<const std::string> lifetime = owner;
    cache.put({"torrent", 0}, {
        std::shared_ptr<const char>(owner, original), owner->size()
    });
    owner.reset();
    auto reader = cache.get({"torrent", 0});
    NUVIO_EXPECT_TRUE(reader.bytes().data() == original);
    cache.put({"torrent", 1}, bytes("efgh"));
    NUVIO_EXPECT_TRUE(!cache.get({"torrent", 0}));
    NUVIO_EXPECT_TRUE(!lifetime.expired());
    NUVIO_EXPECT_EQ(std::string(reader.bytes().begin(), reader.bytes().end()), std::string("abcd"));
    NUVIO_EXPECT_EQ(cache.stats().used_bytes, std::uint64_t(4));
    reader = {};
    NUVIO_EXPECT_TRUE(lifetime.expired());
}

NUVIO_TEST("verified reads stay available when the cache is disabled") {
    nuvio::cache::VerifiedPieceCache cache(0);
    const auto reader = bytes("abcd");
    cache.put({"torrent", 0}, reader);
    NUVIO_EXPECT_TRUE(!cache.get({"torrent", 0}));
    NUVIO_EXPECT_EQ(reader.size(), std::size_t(4));
    NUVIO_EXPECT_EQ(cache.stats().used_bytes, std::uint64_t(0));
}

NUVIO_TEST("verified cache batches only consecutive immutable snapshots within the budget") {
    nuvio::cache::VerifiedPieceCache cache(20);
    cache.put({"torrent", 0}, bytes("aaaa"));
    cache.put({"torrent", 1}, bytes("bbbb"));
    cache.put({"torrent", 2}, bytes("cccc"));
    cache.put({"torrent", 4}, bytes("eeee"));
    cache.put({"other", 3}, bytes("dddd"));
    auto run = cache.following({"torrent", 0}, 4, 20);
    NUVIO_EXPECT_EQ(run.size(), std::size_t(2));
    NUVIO_EXPECT_EQ(std::string(run.back().bytes().begin(), run.back().bytes().end()), std::string("bbbb"));
    NUVIO_EXPECT_EQ(std::string(run.front().bytes().begin(), run.front().bytes().end()), std::string("cccc"));
    NUVIO_EXPECT_EQ(cache.following({"torrent", 0}, 4, 4).size(), std::size_t(1));
    NUVIO_EXPECT_EQ(cache.following({"torrent", 0}, 1, 20).size(), std::size_t(1));
    NUVIO_EXPECT_TRUE(cache.following({"torrent", 0}, 4, 3).empty());
    cache.erase_torrent("torrent");
    NUVIO_EXPECT_TRUE(cache.following({"torrent", 0}, 4, 20).empty());
    NUVIO_EXPECT_EQ(std::string(run.back().bytes().begin(), run.back().bytes().end()), std::string("bbbb"));
}

NUVIO_TEST("batched hits promote only the pieces inside the byte budget") {
    nuvio::cache::VerifiedPieceCache cache(8);
    cache.put({"torrent", 1}, bytes("aaaa"));
    cache.put({"torrent", 2}, bytes("bbbb"));
    NUVIO_EXPECT_EQ(cache.following({"torrent", 0}, 2, 4).size(), std::size_t(1));
    NUVIO_EXPECT_EQ(cache.stats().hits, std::uint64_t(1));
    NUVIO_EXPECT_EQ(cache.stats().misses, std::uint64_t(0));
    cache.put({"torrent", 3}, bytes("cccc"));
    NUVIO_EXPECT_TRUE(cache.contains({"torrent", 1}));
    NUVIO_EXPECT_TRUE(!cache.contains({"torrent", 2}));
}
