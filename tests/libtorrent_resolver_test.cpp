#include "test_support.hpp"

// The scripted name lookups replace getaddrinfo() for this test executable.
#if defined(__linux__)

#include <libtorrent/aux_/resolver.hpp>
#include <libtorrent/error_code.hpp>
#include <libtorrent/io_context.hpp>

#include <dlfcn.h>
#include <netdb.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr std::string_view test_domain = ".starlit-test.invalid";

// Names starting with "stuck" do not return until release_stuck() is called.
std::mutex lookup_mutex;
std::condition_variable lookup_changed;
bool stuck_released = false;
int stuck_lookups = 0;

void hold_stuck() {
    std::lock_guard lock(lookup_mutex);
    stuck_released = false;
}

bool wait_for_stuck(const int count) {
    std::unique_lock lock(lookup_mutex);
    return lookup_changed.wait_for(lock, 5s, [=] { return stuck_lookups == count; });
}

void release_stuck() {
    std::unique_lock lock(lookup_mutex);
    stuck_released = true;
    lookup_changed.notify_all();
    lookup_changed.wait_for(lock, 5s, [] { return stuck_lookups == 0; });
}

struct Answers {
    std::vector<std::string> hosts;
    std::vector<lt::error_code> errors;

    lt::aux::resolver_interface::callback_t expect(std::string host) {
        return [this, host = std::move(host)](
            const lt::error_code& error,
            const std::vector<lt::address>& addresses
        ) {
            NUVIO_EXPECT_EQ(addresses.empty(), static_cast<bool>(error));
            hosts.push_back(host);
            errors.push_back(error);
        };
    }
};

std::string test_host(const std::string& name) {
    return name + std::string(test_domain);
}

}

extern "C" int getaddrinfo(
    const char* const node,
    const char* const service,
    const addrinfo* const hints,
    addrinfo** const result
) {
    using Function = int (*)(const char*, const char*, const addrinfo*, addrinfo**);
    static const auto system = reinterpret_cast<Function>(dlsym(RTLD_NEXT, "getaddrinfo"));
    const std::string_view name = node == nullptr ? std::string_view{} : node;
    if (!name.ends_with(test_domain)) {
        return system(node, service, hints, result);
    }
    if (name.starts_with("stuck")) {
        std::unique_lock lock(lookup_mutex);
        ++stuck_lookups;
        lookup_changed.notify_all();
        lookup_changed.wait(lock, [] { return stuck_released; });
        --stuck_lookups;
        lookup_changed.notify_all();
        return EAI_AGAIN;
    }
    return name.starts_with("missing") ? EAI_NONAME : system("127.0.0.1", service, hints, result);
}

NUVIO_TEST("names that do not answer do not delay other tracker lookups") {
    hold_stuck();
    lt::io_context context;
    lt::aux::resolver resolver(context);
    Answers answers;
    for (const auto* const name : {"stuck-1", "stuck-2", "stuck-3", "working", "missing"}) {
        resolver.async_resolve(test_host(name), {}, answers.expect(name));
    }
    const auto deadline = Clock::now() + 5s;
    while (answers.hosts.size() < 2 && Clock::now() < deadline) {
        context.run_for(10ms);
    }
    const auto before_release = answers.hosts.size();
    release_stuck();
    context.run_for(5s);
    NUVIO_EXPECT_EQ(before_release, std::size_t(2));
    NUVIO_EXPECT_EQ(answers.hosts.size(), std::size_t(5));

    // Both results now come from the cache, without another lookup.
    resolver.async_resolve(test_host("working"), lt::aux::resolver_interface::cache_only, answers.expect("cached"));
    context.restart();
    context.run_for(5s);
    NUVIO_EXPECT_EQ(answers.hosts.back(), std::string("cached"));
    NUVIO_EXPECT_TRUE(!answers.errors.back());
}

NUVIO_TEST("a full set of unanswered lookups queues further names and finishes them later") {
    hold_stuck();
    lt::io_context context;
    lt::aux::resolver resolver(context);
    Answers answers;
    constexpr int parallel_lookups = 24;
    for (int index = 0; index < parallel_lookups; ++index) {
        resolver.async_resolve(test_host("stuck-" + std::to_string(index)), {}, answers.expect("stuck"));
    }
    resolver.async_resolve(test_host("queued"), {}, answers.expect("queued"));
    const auto saturated = wait_for_stuck(parallel_lookups);
    context.run_for(50ms);
    const auto answered_while_full = answers.hosts.size();
    release_stuck();
    context.restart();
    context.run_for(5s);
    NUVIO_EXPECT_TRUE(saturated);
    NUVIO_EXPECT_EQ(answered_while_full, std::size_t(0));
    NUVIO_EXPECT_EQ(answers.hosts.size(), std::size_t(parallel_lookups + 1));
}

NUVIO_TEST("aborting name lookups does not wait for names that do not answer") {
    hold_stuck();
    Answers answers;
    const auto started = Clock::now();
    {
        lt::io_context context;
        lt::aux::resolver resolver(context);
        resolver.async_resolve(
            test_host("stuck"),
            lt::aux::resolver_interface::abort_on_shutdown,
            answers.expect("stuck")
        );
        const auto running = wait_for_stuck(1);
        resolver.abort();
        // Returns once nothing is outstanding, as the session's network thread does.
        context.run_for(5s);
        NUVIO_EXPECT_TRUE(running);
    }
    const auto elapsed = Clock::now() - started;
    release_stuck();
    NUVIO_EXPECT_TRUE(elapsed < 4s);
    NUVIO_EXPECT_EQ(answers.errors.size(), std::size_t(1));
    NUVIO_EXPECT_TRUE(answers.errors.front() == boost::asio::error::operation_aborted);
}

NUVIO_TEST("destroying the resolver while a name is being looked up is safe") {
    hold_stuck();
    Answers answers;
    {
        lt::io_context context;
        lt::aux::resolver resolver(context);
        resolver.async_resolve(test_host("stuck"), {}, answers.expect("stuck"));
        NUVIO_EXPECT_TRUE(wait_for_stuck(1));
    }
    release_stuck();
    NUVIO_EXPECT_EQ(answers.hosts.size(), std::size_t(0));
}

#endif
