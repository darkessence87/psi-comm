// Speed of psi-comm: what one notification, one guarded call, one request through a strategy cost.
// Parts (all when none is named): event attribute safecaller strategy callhelper

#include "psi/comm/Attribute.h"
#include "psi/comm/AttributeAsync.h"
#include "psi/comm/CallHelper.h"
#include "psi/comm/Event.h"
#include "psi/comm/EventAsync.h"
#include "psi/comm/SafeCaller.h"
#include "psi/comm/Synched.h"
#include "psi/comm/call_strategy/cb/AsyncCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/CachedCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/FullySyncCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/PartlySuppressedCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/SuppressedCbStrategy.hpp"
#include "psi/comm/call_strategy/ev/CachedEvStrategy.hpp"
#include "psi/comm/call_strategy/ev/FullySyncEvStrategy.hpp"
#include "psi/comm/call_strategy/ev/SuppressedEvStrategy.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-libc-call"
#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma clang diagnostic ignored "-Wglobal-constructors"
#pragma clang diagnostic ignored "-Wexit-time-destructors"

// Every allocation of the program is counted: an allocation per call is what to look for.
static size_t g_allocations = 0;

void *operator new(size_t size)
{
    ++g_allocations;
    if (void *p = std::malloc(size ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void *p) noexcept
{
    std::free(p);
}

void operator delete(void *p, size_t) noexcept
{
    std::free(p);
}

namespace {

using namespace psi::comm;
using Clock = std::chrono::steady_clock;

volatile uint64_t g_sink = 0;

template <typename Fn>
void measure(const char *what, Fn &&fn)
{
    // warm up, then as many rounds as fit into about 0.2 s
    for (int i = 0; i < 200; ++i) {
        fn();
    }
    size_t rounds = 1000;
    double seconds = 0;
    size_t allocations = 0;
    while (true) {
        const size_t allocBefore = g_allocations;
        const auto start = Clock::now();
        for (size_t i = 0; i < rounds; ++i) {
            fn();
        }
        seconds = std::chrono::duration<double>(Clock::now() - start).count();
        allocations = g_allocations - allocBefore;
        if (seconds > 0.2 || rounds > (size_t(1) << 30)) {
            break;
        }
        rounds *= 4;
    }
    std::printf("%-58s %9.1f ns  %6.2f allocations\n", what, seconds / double(rounds) * 1e9, double(allocations) / double(rounds));
}

/// Runs the given function at once: the cost of the library around an asynchronous call, without a queue.
struct InlineStrategy {
    void asyncCall(std::function<void()> &&fn)
    {
        fn();
    }
};

struct Key : Comparable {
    explicit Key(size_t v = 0)
        : value(v)
    {
    }
    size_t hashCode() const override
    {
        return value;
    }
    size_t value;
};

bool wanted(int argc, char **argv, const char *part)
{
    if (argc < 2) {
        return true;
    }
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], part)) {
            return true;
        }
    }
    return false;
}

void benchEvent()
{
    std::printf("\n== Event ==\n");
    for (const size_t listeners : {0u, 1u, 4u, 8u, 16u, 64u}) {
        Event<int> event;
        std::vector<Subscription> subs;
        uint64_t sum = 0;
        for (size_t i = 0; i < listeners; ++i) {
            subs.emplace_back(event.subscribe([&sum](int v) { sum += uint64_t(v); }));
        }
        char name[64];
        std::snprintf(name, sizeof(name), "notify, %zu listeners", listeners);
        measure(name, [&]() { event.notify(1); });
        g_sink += sum;
    }
    {
        Event<std::string> event;
        uint64_t sum = 0;
        auto sub = event.subscribe([&sum](std::string v) { sum += v.size(); });
        const std::string text(100, 'x');
        measure("notify, 1 listener taking a 100-char string by value", [&]() { event.notify(text); });
        g_sink += sum;
    }
    {
        Event<const std::string &> event;
        uint64_t sum = 0;
        auto sub = event.subscribe([&sum](const std::string &v) { sum += v.size(); });
        const std::string text(100, 'x');
        measure("notify, 1 listener taking it by const reference", [&]() { event.notify(text); });
        g_sink += sum;
    }
    {
        Event<int> event;
        measure("subscribe + unsubscribe", [&]() { auto sub = event.subscribe([](int) {}); });
        std::vector<Subscription> subs;
        for (size_t i = 0; i < 100; ++i) {
            subs.emplace_back(event.subscribe([](int) {}));
        }
        measure("subscribe + unsubscribe, 100 others subscribed", [&]() { auto sub = event.subscribe([](int) {}); });
    }
    {
        InlineStrategy strategy;
        EventAsync<InlineStrategy, Event<int>> event(strategy);
        uint64_t sum = 0;
        auto sub = event.subscribe([&sum](int v) { sum += uint64_t(v); });
        measure("EventAsync notify, 1 listener (strategy runs it at once)", [&]() { event.notify(1); });
        g_sink += sum;
    }
}

void benchAttribute()
{
    std::printf("\n== Attribute ==\n");
    {
        Attribute<int> attribute;
        uint64_t sum = 0;
        auto sub = attribute.subscribe([&sum](int, int v) { sum += uint64_t(v); });
        int next = 0;
        measure("setValue, new value, 1 listener", [&]() { attribute.setValue(int(++next)); });
        measure("setValue, same value", [&]() { attribute.setValue(int(next)); });
        measure("value()", [&]() { g_sink += uint64_t(attribute.value()); });
        g_sink += sum;
    }
    {
        Attribute<std::string> attribute;
        uint64_t sum = 0;
        auto sub = attribute.subscribe([&sum](std::string, std::string v) { sum += v.size(); });
        const std::string a(100, 'a');
        const std::string b(100, 'b');
        bool flip = false;
        measure("setValue, new 100-char string, 1 listener", [&]() {
            flip = !flip;
            attribute.setValue(std::string(flip ? a : b));
        });
        g_sink += sum;
    }
    {
        InlineStrategy strategy;
        AttributeAsync<int> attribute(strategy);
        uint64_t sum = 0;
        auto sub = attribute.subscribe([&sum](int, int v) { sum += uint64_t(v); });
        int next = 0;
        measure("AttributeAsync setValue, new value, 1 listener", [&]() { attribute.setValue(int(++next)); });
        g_sink += sum;
    }
}

void benchSafeCaller()
{
    std::printf("\n== SafeCaller, Synched ==\n");
    int owner = 0;
    {
        measure("SafeCaller created and destroyed", [&]() { SafeCaller guard(&owner); });
    }
    SafeCaller guard(&owner);
    uint64_t sum = 0;
    measure("invoke(): wrap a function", [&]() {
        auto fn = guard.invoke([&sum]() { ++sum; });
        g_sink += sizeof(fn);
    });
    measure("invoke(): wrap and call", [&]() { guard.invoke([&sum]() { ++sum; })(); });
    measure("invoke(): wrap into std::function and call", [&]() {
        std::function<void()> fn = guard.invoke([&sum]() { ++sum; });
        fn();
    });
    {
        const auto wrapped = guard.invoke([&sum](int v) { sum += uint64_t(v); });
        measure("call of an already wrapped function", [&]() { wrapped(1); });
    }
    {
        const std::string name = "onSomethingHappened";
        measure("invoke() with a name of 19 chars: wrap and call", [&]() { guard.invoke([&sum]() { ++sum; }, nullptr, name)(); });
    }
    {
        Synched<std::vector<int>> synched(std::make_shared<std::vector<int>>(4, 1));
        measure("Synched: one locked access", [&]() { g_sink += synched->size(); });
    }
    g_sink += sum;
}

void benchStrategy()
{
    std::printf("\n== Call strategies (the request answers at once) ==\n");
    uint64_t sum = 0;
    {
        AsyncCbStrategy<int> strategy;
        measure("AsyncCbStrategy: request + response", [&]() {
            strategy.processRequest([](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        FullySyncCbStrategy<int> strategy;
        measure("FullySyncCbStrategy: request + response", [&]() {
            strategy.processRequest([](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        SuppressedCbStrategy<int> strategy;
        measure("SuppressedCbStrategy: request + response", [&]() {
            strategy.processRequest([](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        PartlySuppressedCbStrategy<int> strategy;
        measure("PartlySuppressedCbStrategy: request + response", [&]() {
            strategy.processRequest([](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        // 16 requests arrive while the first is in work; then the answer comes
        FullySyncCbStrategy<int> strategy;
        std::vector<std::function<void(int)>> waiting;
        measure("FullySyncCbStrategy: 16 queued requests, then answers", [&]() {
            for (int i = 0; i < 16; ++i) {
                strategy.processRequest([&waiting](std::function<void(int)> cb) { waiting.emplace_back(std::move(cb)); },
                                        [&sum](int v) { sum += uint64_t(v); });
            }
            for (size_t i = 0; i < waiting.size(); ++i) {
                waiting[i](1);
            }
            waiting.clear();
        });
    }
    {
        SuppressedCbStrategy<int> strategy;
        std::vector<std::function<void(int)>> waiting;
        measure("SuppressedCbStrategy: 16 queued requests, one answer", [&]() {
            for (int i = 0; i < 16; ++i) {
                strategy.processRequest([&waiting](std::function<void(int)> cb) { waiting.emplace_back(std::move(cb)); },
                                        [&sum](int v) { sum += uint64_t(v); });
            }
            for (size_t i = 0; i < waiting.size(); ++i) {
                waiting[i](1);
            }
            waiting.clear();
        });
    }
    {
        CachedCbStrategy<Key, int> strategy;
        strategy.processRequest(Key(7), [](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        measure("CachedCbStrategy: answer from the cache", [&]() {
            strategy.processRequest(Key(7), [](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
        for (size_t i = 0; i < 1000; ++i) {
            strategy.processRequest(Key(100 + i), [](std::function<void(int)> cb) { cb(1); }, [](int) {});
        }
        measure("CachedCbStrategy: answer from a cache of 1000 keys", [&]() {
            strategy.processRequest(Key(600), [](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        size_t next = 0;
        CachedCbStrategy<Key, int> strategy;
        measure("CachedCbStrategy: a new key (request + response)", [&]() {
            if ((++next & 0xfff) == 0) {
                strategy.reset();
            }
            strategy.processRequest(Key(next & 0xfff), [](std::function<void(int)> cb) { cb(1); }, [&sum](int v) { sum += uint64_t(v); });
        });
    }
    {
        FullySyncEvStrategy<TypeList<int>, TypeList<int>> strategy;
        measure("FullySyncEvStrategy: request + response + event", [&]() {
            strategy.processRequest([](std::function<bool(int)> cb) { cb(1); }, [](int) { return true; },
                                    [&sum](int v) { sum += uint64_t(v); });
            strategy.processEvent(1);
        });
    }
    {
        SuppressedEvStrategy<TypeList<int>, TypeList<int>> strategy;
        measure("SuppressedEvStrategy: request + response + event", [&]() {
            strategy.processRequest([](std::function<bool(int)> cb) { cb(1); }, [](int) { return true; },
                                    [&sum](int v) { sum += uint64_t(v); });
            strategy.processEvent(1);
        });
    }
    g_sink += sum;
}

void benchCallHelper()
{
    std::printf("\n== CallHelper (every request answers at once) ==\n");
    uint64_t sum = 0;
    for (const size_t count : {1u, 4u, 16u, 64u}) {
        call_helper::Requests<int> requests;
        for (size_t i = 0; i < count; ++i) {
            requests.emplace_back(std::make_shared<call_helper::Request<int>>([](call_helper::ResponseCb<int> cb) { cb(1); }));
        }
        char name[64];
        std::snprintf(name, sizeof(name), "runAll, %zu requests", count);
        measure(name, [&]() { call_helper::runAll<int>(requests, [&sum](std::vector<int> r) { sum += r.size(); }); });

        InlineStrategy strategy;
        std::snprintf(name, sizeof(name), "runAllAsync, %zu requests (run at once)", count);
        measure(name, [&]() { call_helper::runAllAsync<InlineStrategy, int>(strategy, requests, [&sum](std::vector<int> r) { sum += r.size(); }); });
    }
    {
        call_helper::Requests<std::string> requests;
        for (size_t i = 0; i < 16; ++i) {
            requests.emplace_back(std::make_shared<call_helper::Request<std::string>>(
                [](call_helper::ResponseCb<std::string> cb) { cb(std::string(100, 'x')); }));
        }
        measure("runAll, 16 requests answering a 100-char string",
                [&]() { call_helper::runAll<std::string>(requests, [&sum](std::vector<std::string> r) { sum += r.size(); }); });
    }
    g_sink += sum;
}

} // namespace

int main(int argc, char **argv)
{
    if (wanted(argc, argv, "event")) {
        benchEvent();
    }
    if (wanted(argc, argv, "attribute")) {
        benchAttribute();
    }
    if (wanted(argc, argv, "safecaller")) {
        benchSafeCaller();
    }
    if (wanted(argc, argv, "strategy")) {
        benchStrategy();
    }
    if (wanted(argc, argv, "callhelper")) {
        benchCallHelper();
    }
    std::printf("\n(checksum %llu)\n", static_cast<unsigned long long>(g_sink));
    return 0;
}

#pragma clang diagnostic pop
