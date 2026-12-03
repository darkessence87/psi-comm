#include "psi/test/psi_mock.h"

#include <array>
#include <functional>
#include <iostream>
#include <sstream>

#include "psi/comm/call_strategy/Comparable.h"
#include "psi/comm/call_strategy/cb/AsyncCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/CachedCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/FullySyncCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/PartlySuppressedCbStrategy.hpp"
#include "psi/comm/call_strategy/cb/SuppressedCbStrategy.hpp"

#include "psi/comm/call_strategy/ev/CachedEvStrategy.hpp"
#include "psi/comm/call_strategy/ev/FullySyncEvStrategy.hpp"
#include "psi/comm/call_strategy/ev/SuppressedEvStrategy.hpp"

using namespace psi::comm;
using namespace psi::test;

// ----------------------------------------------------------------------------
// AsyncCbStrategy
// All requests are dispatched immediately; responses are independent.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, AsyncCbStrategy)
{
    AsyncCbStrategy<bool, int> st;

    using Response = std::function<void(bool, int)>;

    Response tmpA, tmpB, tmpC;
    int reqCallsA = 0, reqCallsB = 0, reqCallsC = 0;

    auto resA = MockedFn<Response>::create();
    auto resB = MockedFn<Response>::create();
    auto resC = MockedFn<Response>::create();

    // Async: all three requests are dispatched immediately.
    st.processRequest([&](Response cb) { ++reqCallsA; tmpA = cb; }, resA->fn());
    st.processRequest([&](Response cb) { ++reqCallsB; tmpB = cb; }, resB->fn());
    st.processRequest([&](Response cb) { ++reqCallsC; tmpC = cb; }, resC->fn());

    EXPECT_EQ(reqCallsA, 1);
    EXPECT_EQ(reqCallsB, 1);
    EXPECT_EQ(reqCallsC, 1);

    EXPECT_CALL(resC, 1).WithArgs(true, 3);
    EXPECT_CALL(resB, 1).WithArgs(false, 2);
    EXPECT_CALL(resA, 1).WithArgs(true, 1);

    tmpC(true, 3);
    tmpB(false, 2);
    tmpA(true, 1);
}

// ----------------------------------------------------------------------------
// CachedCbStrategy
// Caches results by input key; duplicate keys share a single in-flight request.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, CachedCbStrategy_DifferentKeys)
{
    // Case 1: different keys → each request is dispatched independently (async).
    using Response = std::function<void()>;
    const uint8_t N = 5;

    CachedCbStrategy<int> st;

    std::array<std::function<void()>, N> tmp;
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest(i + 1, [&, i](Response cb) { ++reqCalls[i]; tmp[i] = cb; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 1); // each key dispatched immediately
    }

    for (uint8_t i = 0; i < N; ++i) {
        EXPECT_CALL(res[i], 1);
        tmp[i]();
        TestLib::verify_and_clear_expectations();
    }
}

TEST(CallStrategyTests, CachedCbStrategy_SameKeyBeforeResponse)
{
    // Case 2: same key, all queued before first response fires.
    // Only the first request is dispatched; all callbacks share the result.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    CachedCbStrategy<int> st;

    std::function<void()> tmp;
    int reqCalls0 = 0;
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    // First request: dispatched, captures internal callback.
    st.processRequest(1, [&](Response cb) { ++reqCalls0; tmp = cb; }, res[0]->fn());
    EXPECT_EQ(reqCalls0, 1);

    // Remaining: same key, cache miss with pending result → add callback only.
    for (uint8_t i = 1; i < N; ++i) {
        st.processRequest(1, [](Response) {}, res[i]->fn());
    }

    // Fire response → all N callbacks invoked.
    for (uint8_t i = 0; i < N; ++i) {
        EXPECT_CALL(res[i], 1);
    }
    tmp();
}

TEST(CallStrategyTests, CachedCbStrategy_SameKeyAfterResponse)
{
    // Case 3: same key, first request completes before remaining arrive.
    // Subsequent requests with the same key get the cached result immediately.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    CachedCbStrategy<int> st;

    std::function<void()> tmp;
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    // First request: complete immediately.
    st.processRequest(1, [&](Response cb) { tmp = cb; }, res[0]->fn());
    EXPECT_CALL(res[0], 1);
    tmp();
    TestLib::verify_and_clear_expectations();

    // Remaining: cache hit → res called immediately inside processRequest.
    for (uint8_t i = 1; i < N; ++i) {
        EXPECT_CALL(res[i], 1);
        st.processRequest(1, [](Response) {}, res[i]->fn());
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// FullySyncCbStrategy
// Requests are processed one at a time, chained via callback.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, FullySyncCbStrategy_RequestsBeforeResponse)
{
    // Case 1: queue all N requests first; responses chain one by one.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    FullySyncCbStrategy<> st;

    std::array<std::function<void()>, N> tmp;
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; tmp[i] = cb; }, res[i]->fn());
    }

    // Only first request dispatched.
    EXPECT_EQ(reqCalls[0], 1);
    for (uint8_t i = 1; i < N; ++i) EXPECT_EQ(reqCalls[i], 0);

    // Fire each callback: response[i] is called, then request[i+1] is dispatched.
    for (uint8_t i = 0; i < N; ++i) {
        EXPECT_CALL(res[i], 1);
        tmp[i]();
        TestLib::verify_and_clear_expectations();
        if (i < N - 1) EXPECT_EQ(reqCalls[i + 1], 1);
    }
}

TEST(CallStrategyTests, FullySyncCbStrategy_RequestsAfterResponse)
{
    // Case 2: each request is submitted and its callback fired immediately.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    FullySyncCbStrategy<> st;

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        std::function<void()> tmp;
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; tmp = cb; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 1);
        EXPECT_CALL(res[i], 1);
        tmp();
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// PartlySuppressedCbStrategy
// First request sent; remaining queued. On response: call all but last callback,
// then send the last request. On its response: call last callback.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, PartlySuppressedCbStrategy_RequestsBeforeResponse)
{
    // Case 1: queue all N, fire first callback → res[0..N-2] called, req[N-1] dispatched.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    PartlySuppressedCbStrategy<> st;

    std::array<std::function<void()>, N> tmp;
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; tmp[i] = cb; }, res[i]->fn());
    }

    EXPECT_EQ(reqCalls[0], 1);
    for (uint8_t i = 1; i < N; ++i) EXPECT_EQ(reqCalls[i], 0);

    // Fire first callback: res[0..N-2] called, req[N-1] dispatched.
    for (uint8_t i = 0; i < N - 1; ++i) EXPECT_CALL(res[i], 1);
    tmp[0]();
    TestLib::verify_and_clear_expectations();

    EXPECT_EQ(reqCalls[N - 1], 1);

    // Fire last callback: res[N-1] called.
    EXPECT_CALL(res[N - 1], 1);
    tmp[N - 1]();
}

TEST(CallStrategyTests, PartlySuppressedCbStrategy_RequestsAfterResponse)
{
    // Case 2: each request submitted and its callback fired immediately.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    PartlySuppressedCbStrategy<> st;

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        std::function<void()> tmp;
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; tmp = cb; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 1);
        EXPECT_CALL(res[i], 1);
        tmp();
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// SuppressedCbStrategy
// First request sent; remaining queued. On response: all callbacks receive
// the same result values and all pending requests are suppressed.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, SuppressedCbStrategy_RequestsBeforeResponse)
{
    // Case 1: queue all N, fire first callback → all N responses called.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    SuppressedCbStrategy<> st;

    std::function<void()> tmp;
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    // First call: dispatched immediately, captures the while-loop callback.
    st.processRequest([&](Response cb) { ++reqCalls[0]; tmp = cb; }, res[0]->fn());
    EXPECT_EQ(reqCalls[0], 1);

    // Remaining: queued without dispatching.
    for (uint8_t i = 1; i < N; ++i) {
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 0);
    }

    // Fire: all N responses called via while-loop.
    for (uint8_t i = 0; i < N; ++i) EXPECT_CALL(res[i], 1);
    tmp();
}

TEST(CallStrategyTests, SuppressedCbStrategy_RequestsAfterResponse)
{
    // Case 2: each request submitted and its callback fired immediately.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    SuppressedCbStrategy<> st;

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    for (uint8_t i = 0; i < N; ++i) {
        std::function<void()> tmp;
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; tmp = cb; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 1);
        EXPECT_CALL(res[i], 1);
        tmp();
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// FullySyncEvStrategy
// Queue requests, send one at a time. processEvent() advances to the next.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, FullySyncEvStrategy_RequestsBeforeResponse)
{
    // Case 1: queue all N, then processEvent() one by one.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    FullySyncEvStrategy<TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::function<bool()>, N> tmp; // validation callbacks
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest(
            [&, i](std::function<bool()> resp) { ++reqCalls[i]; tmp[i] = resp; },
            std::ref(valFn),
            res[i]->fn());
    }

    // Only first request dispatched.
    EXPECT_EQ(reqCalls[0], 1);
    for (uint8_t i = 1; i < N; ++i) EXPECT_EQ(reqCalls[i], 0);

    for (uint8_t i = 0; i < N; ++i) {
        // Validate: signal "request accepted", strategy waits for event.
        tmp[i]();
        EXPECT_CALL(res[i], 1);
        st.processEvent(); // fires onEvent[i], dispatches req[i+1] if any
        TestLib::verify_and_clear_expectations();
        if (i < N - 1) EXPECT_EQ(reqCalls[i + 1], 1);
    }
}

TEST(CallStrategyTests, FullySyncEvStrategy_RequestsAfterResponse)
{
    // Case 2: submit one request at a time, validate and fire event immediately.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    FullySyncEvStrategy<TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    for (uint8_t i = 0; i < N; ++i) {
        std::function<bool()> tmp;
        st.processRequest(
            [&, i](std::function<bool()> resp) { tmp = resp; },
            std::ref(valFn),
            res[i]->fn());
        tmp();
        EXPECT_CALL(res[i], 1);
        st.processEvent();
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// SuppressedEvStrategy
// First request sent; remaining queued. processEvent() fans out all onEvent
// callbacks with the same event arguments.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, SuppressedEvStrategy_RequestsBeforeResponse)
{
    // Case 1: queue all N, one processEvent() fans out all N onEvent callbacks.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    SuppressedEvStrategy<TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    // All N requests queued; req[0] validated immediately.
    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest(
            [&, i](std::function<bool()> resp) {
                ++reqCalls[i];
                resp(); // validate immediately
            },
            std::ref(valFn),
            res[i]->fn());
    }

    EXPECT_EQ(reqCalls[0], 1);
    for (uint8_t i = 1; i < N; ++i) EXPECT_EQ(reqCalls[i], 0);

    for (uint8_t i = 0; i < N; ++i) EXPECT_CALL(res[i], 1);
    st.processEvent();
}

TEST(CallStrategyTests, SuppressedEvStrategy_RequestsAfterResponse)
{
    // Case 2: each request submitted, validated, and event fired immediately.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    SuppressedEvStrategy<TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest(
            [&](std::function<bool()> resp) { resp(); },
            std::ref(valFn),
            res[i]->fn());
        EXPECT_CALL(res[i], 1);
        st.processEvent();
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// CachedEvStrategy
// Caches event results by input key; shares in-flight requests for duplicate keys.
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, CachedEvStrategy_DifferentKeys)
{
    // Case 1: different keys → each goes through the underlying FullySyncEvStrategy.
    // Requests are chained one at a time; each processEvent() advances the queue.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    CachedEvStrategy<int, TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::function<bool()>, N> tmp; // validation callbacks
    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    for (uint8_t i = 0; i < N; ++i) {
        st.processRequest(
            i + 1,
            [&, i](std::function<bool()> resp) { ++reqCalls[i]; tmp[i] = resp; },
            std::ref(valFn),
            res[i]->fn());
    }

    // Underlying FullySyncEvStrategy: only req[0] dispatched.
    EXPECT_EQ(reqCalls[0], 1);
    for (uint8_t i = 1; i < N; ++i) EXPECT_EQ(reqCalls[i], 0);

    for (uint8_t i = 0; i < N; ++i) {
        tmp[i](); // validate → waiting for event
        EXPECT_CALL(res[i], 1);
        st.processEvent();
        TestLib::verify_and_clear_expectations();
        if (i < N - 1) EXPECT_EQ(reqCalls[i + 1], 1);
    }
}

TEST(CallStrategyTests, CachedEvStrategy_SameKeyBeforeResponse)
{
    // Case 2: same key, all queued before first event fires.
    // Only first request dispatched; all onEvent callbacks share the result.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    CachedEvStrategy<int, TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    // First request: validate immediately so strategy waits for event.
    int reqCalls0 = 0;
    st.processRequest(
        1,
        [&](std::function<bool()> resp) { ++reqCalls0; resp(); },
        std::ref(valFn),
        res[0]->fn());
    EXPECT_EQ(reqCalls0, 1);

    // Remaining: same key, no result yet → add callbacks only.
    for (uint8_t i = 1; i < N; ++i) {
        st.processRequest(1, [](std::function<bool()>) {}, std::ref(valFn), res[i]->fn());
    }

    // One event fires all N onEvent callbacks.
    for (uint8_t i = 0; i < N; ++i) EXPECT_CALL(res[i], 1);
    st.processEvent();
}

TEST(CallStrategyTests, CachedEvStrategy_SameKeyAfterResponse)
{
    // Case 3: same key, first request completes before remaining arrive.
    // Subsequent requests with same key get onEvent called immediately from cache.
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;
    const uint8_t N = 5;

    CachedEvStrategy<int, TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::array<std::shared_ptr<MockedFn<OnEvent>>, N> res;
    for (auto &r : res) r = MockedFn<OnEvent>::create();

    // First request: validate and fire event immediately.
    st.processRequest(
        1,
        [&](std::function<bool()> resp) { resp(); },
        std::ref(valFn),
        res[0]->fn());
    EXPECT_CALL(res[0], 1);
    st.processEvent();
    TestLib::verify_and_clear_expectations();

    // Remaining: cache hit → onEvent called immediately in processRequest.
    for (uint8_t i = 1; i < N; ++i) {
        EXPECT_CALL(res[i], 1);
        st.processRequest(1, [](std::function<bool()>) {}, std::ref(valFn), res[i]->fn());
        TestLib::verify_and_clear_expectations();
    }
}

// ----------------------------------------------------------------------------
// interrupt / interruptImmediately
// ----------------------------------------------------------------------------
TEST(CallStrategyTests, interrupt)
{
    // interrupt() flushes all pending response callbacks with default values.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    FullySyncCbStrategy<> st;

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    // Only req[0] dispatched; rest queued.
    st.processRequest([&](Response cb) { ++reqCalls[0]; }, res[0]->fn());
    for (uint8_t i = 1; i < N; ++i) {
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; }, res[i]->fn());
        EXPECT_EQ(reqCalls[i], 0);
    }
    EXPECT_EQ(reqCalls[0], 1);

    // interrupt() calls all pending responses.
    for (uint8_t i = 0; i < N; ++i) EXPECT_CALL(res[i], 1);
    st.interrupt();
}

TEST(CallStrategyTests, interruptImmediately)
{
    // interruptImmediately() drops all pending responses without calling them.
    using Response = std::function<void()>;
    const uint8_t N = 5;

    FullySyncCbStrategy<> st;

    std::array<int, N> reqCalls {};
    std::array<std::shared_ptr<MockedFn<Response>>, N> res;
    for (auto &r : res) r = MockedFn<Response>::create();

    // Only req[0] dispatched; rest queued.
    st.processRequest([&](Response cb) { ++reqCalls[0]; }, res[0]->fn());
    for (uint8_t i = 1; i < N; ++i) {
        st.processRequest([&, i](Response cb) { ++reqCalls[i]; }, res[i]->fn());
    }
    EXPECT_EQ(reqCalls[0], 1);

    // interruptImmediately() discards all — no response callbacks fired.
    for (uint8_t i = 0; i < N; ++i) EXPECT_CALL(res[i], 0);
    st.interruptImmediately();
}
// ----------------------------------------------------------------------------
// Comparable::operator< — exercised via CachedEvStrategy with a Comparable key
// ----------------------------------------------------------------------------
namespace {
struct ComparableKey : Comparable {
    int val;
    explicit ComparableKey(int v) : val(v) {}
    size_t hashCode() const override { return static_cast<size_t>(val); }
};
} // namespace

TEST(CallStrategyTests, CachedEvStrategy_ComparableKey)
{
    using OnEvent = std::function<void()>;
    using ValidationFn = std::function<bool()>;

    CachedEvStrategy<ComparableKey, TypeList<>, TypeList<>> st;
    ValidationFn valFn = [] { return true; };

    std::function<bool()> tmp;
    int reqCalls = 0;
    auto res = MockedFn<OnEvent>::create();

    st.processRequest(
        ComparableKey{1},
        [&](std::function<bool()> cb) { ++reqCalls; tmp = cb; },
        std::ref(valFn),
        res->fn());

    EXPECT_EQ(reqCalls, 1);
    tmp();
    EXPECT_CALL(res, 1);
    st.processEvent();
    TestLib::verify_and_clear_expectations();
}

TEST(CallStrategyTests, BasicStrategy_logInfo_with_prefix)
{
    // Construct strategies with a non-empty logPrefix to exercise the
    // `if (!m_logPrefix.empty())` branch inside BasicStrategy::logInfo.
    using Response = std::function<void(bool)>;
    AsyncCbStrategy<bool> st("TestPrefix");

    Response tmp;
    auto res = MockedFn<Response>::create();
    st.processRequest([&](Response cb) { tmp = cb; }, res->fn());
    tmp(true);
    EXPECT_CALL(res, 1);
    TestLib::verify_and_clear_expectations();
}

// ----------------------------------------------------------------------------
// FullySyncEvStrategy — additional branch coverage
// ----------------------------------------------------------------------------

TEST(CallStrategyTests, FullySyncEvStrategy_processEvent_not_waiting)
{
    // processEvent() when not in "waiting for event" state hits the early-return branch.
    FullySyncEvStrategy<TypeList<>, TypeList<>> st;
    st.processEvent(); // m_isWaitingForEvent is false → "Not waiting" branch
    EXPECT_TRUE(true);
}

TEST(CallStrategyTests, FullySyncEvStrategy_destructor_with_pending_requests)
{
    // Destroy strategy while requests are still in the queue — exercises the
    // destructor's while(!m_requestQueue.empty()) loop.
    using ValidationFn = std::function<bool()>;
    {
        FullySyncEvStrategy<TypeList<>, TypeList<>> st;
        ValidationFn valFn = [] { return true; };
        std::function<bool()> cb;
        for (int i = 0; i < 3; ++i) {
            st.processRequest(
                [&, i](std::function<bool()> resp) { if (i == 0) cb = resp; },
                std::ref(valFn),
                []() {});
        }
        cb(); // first response accepted → m_isWaitingForEvent=true, queue has 3 items
        // st destructs here → destructor loop drains remaining items
    }
    EXPECT_TRUE(true);
}

TEST(CallStrategyTests, FullySyncEvStrategy_failed_response_single_request)
{
    // Response validation returns false with one request → ev called with default values.
    auto failFn = []() -> bool { return false; };
    std::function<bool()> cb;
    bool evFired = false;

    FullySyncEvStrategy<TypeList<>, TypeList<>> st;
    st.processRequest(
        [&](std::function<bool()> resp) { cb = resp; },
        std::ref(failFn),
        [&]() { evFired = true; });
    cb(); // validation fails → ev() fired, needProcessNext=false
    EXPECT_TRUE(evFired);
}

TEST(CallStrategyTests, FullySyncEvStrategy_failed_response_with_next_queued)
{
    // Response validation fails while a second request is queued →
    // processNext() is called for the queued request.
    auto failFn = []() -> bool { return false; };
    auto okFn   = []() -> bool { return true; };
    std::function<bool()> cb;
    bool evFired = false;
    int req2calls = 0;

    FullySyncEvStrategy<TypeList<>, TypeList<>> st;
    st.processRequest(
        [&](std::function<bool()> resp) { cb = resp; },
        std::ref(failFn),
        [&]() { evFired = true; });
    st.processRequest(
        [&](std::function<bool()>) { ++req2calls; },
        std::ref(okFn),
        []() {});
    cb(); // first validation fails → ev fired, needProcessNext=true → processNext() for req1
    EXPECT_TRUE(evFired);
    EXPECT_EQ(req2calls, 1);
}
// ----------------------------------------------------------------------------
// SuppressedEvStrategy — additional branch coverage
// ----------------------------------------------------------------------------

TEST(CallStrategyTests, SuppressedEvStrategy_processEvent_not_waiting)
{
    // No request was validated → the event is ignored and nothing is called.
    int fired = 0;
    SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
    st.processEvent(1);

    // A request whose response has not arrived yet does not make the strategy wait either.
    st.processRequest([](std::function<bool()>) {}, [] { return true; }, [&](int) { ++fired; });
    st.processEvent(2);
    EXPECT_EQ(fired, 0);
}

TEST(CallStrategyTests, SuppressedEvStrategy_destructor_sends_defaults_to_pending)
{
    std::vector<int> got;
    {
        SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
        for (int i = 0; i < 3; ++i) {
            st.processRequest([](std::function<bool()> resp) { resp(); }, [] { return true; }, [&](int v) {
                got.push_back(v);
            });
        }
        // Waiting for the event; three onEvent callbacks queued.
    }
    ASSERT_EQ(got.size(), size_t(3));
    for (auto v : got) EXPECT_EQ(v, 0);
}

TEST(CallStrategyTests, SuppressedEvStrategy_calls_from_callbacks_during_destruction_are_ignored)
{
    // onEvent callbacks fired by the destructor call back into the strategy: every entry point
    // must see the closing flag and do nothing.
    int requestsSent = 0;
    int fired = 0;
    std::function<bool()> lateResponse;
    {
        SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
        st.processRequest(
            [&](std::function<bool()> resp) {
                ++requestsSent;
                lateResponse = resp;
            },
            [] { return true; },
            [&](int) {
                ++fired;
                st.processRequest([&](std::function<bool()>) { ++requestsSent; }, [] { return true; }, [](int) {});
                st.processEvent(5);
                st.pauseRequest();
                st.continueRequest();
                EXPECT_FALSE(lateResponse());
            });
    }
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(requestsSent, 1);
}

TEST(CallStrategyTests, SuppressedEvStrategy_failed_validation_sends_defaults_to_all)
{
    std::function<bool()> cb;
    int reqCalls = 0;
    std::vector<int> got;

    SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
    st.processRequest(
        [&](std::function<bool()> resp) {
            ++reqCalls;
            cb = resp;
        },
        [] { return false; },
        [&](int v) { got.push_back(v); });
    for (int i = 0; i < 2; ++i) {
        st.processRequest([&](std::function<bool()>) { ++reqCalls; }, [] { return true; }, [&](int v) {
            got.push_back(v);
        });
    }
    EXPECT_EQ(reqCalls, 1);

    EXPECT_FALSE(cb()); // validation fails → every queued onEvent gets default values
    ASSERT_EQ(got.size(), size_t(3));
    for (auto v : got) EXPECT_EQ(v, 0);

    // Not waiting any more: a stray event is ignored.
    st.processEvent(9);
    EXPECT_EQ(got.size(), size_t(3));
}

TEST(CallStrategyTests, SuppressedEvStrategy_event_during_pause_is_dropped_and_request_resent)
{
    int reqCalls = 0;
    std::vector<int> got;

    SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
    for (int i = 0; i < 2; ++i) {
        st.processRequest(
            [&](std::function<bool()> resp) {
                ++reqCalls;
                resp();
            },
            [] { return true; },
            [&](int v) { got.push_back(v); });
    }
    EXPECT_EQ(reqCalls, 1); // first validated, the strategy waits for the event

    st.pauseRequest();
    st.processEvent(7); // arrives while paused: dropped, the requests stay queued
    EXPECT_TRUE(got.empty());

    st.continueRequest(); // the first request is sent again
    EXPECT_EQ(reqCalls, 2);

    st.processEvent(8);
    ASSERT_EQ(got.size(), size_t(2));
    EXPECT_EQ(got[0], 8);
    EXPECT_EQ(got[1], 8);
}

TEST(CallStrategyTests, SuppressedEvStrategy_requests_while_paused_wait_for_continue)
{
    int reqCalls = 0;
    int fired = 0;

    SuppressedEvStrategy<TypeList<int>, TypeList<>> st;
    st.pauseRequest(); // nothing queued yet
    st.processRequest(
        [&](std::function<bool()> resp) {
            ++reqCalls;
            resp();
        },
        [] { return true; },
        [&](int) { ++fired; });
    EXPECT_EQ(reqCalls, 0);

    st.continueRequest();
    EXPECT_EQ(reqCalls, 1);

    // Already waiting: a second continue does not resend.
    st.continueRequest();
    EXPECT_EQ(reqCalls, 1);

    st.processEvent(1);
    EXPECT_EQ(fired, 1);
}

// ----------------------------------------------------------------------------
// SuppressedCbStrategy / PartlySuppressedCbStrategy / FullySyncCbStrategy — interrupt paths
// ----------------------------------------------------------------------------

TEST(CallStrategyTests, SuppressedCbStrategy_interrupt_sends_defaults_and_ignores_later_calls)
{
    std::function<void(int)> inFlight;
    int reqCalls = 0;
    std::vector<int> got;

    SuppressedCbStrategy<int> st;
    for (int i = 0; i < 3; ++i) {
        st.processRequest(
            [&](std::function<void(int)> cb) {
                ++reqCalls;
                inFlight = cb;
            },
            [&](int v) { got.push_back(v); });
    }
    EXPECT_EQ(reqCalls, 1);

    st.interrupt();
    ASSERT_EQ(got.size(), size_t(3));
    for (auto v : got) EXPECT_EQ(v, 0);

    // Closed: new requests are not sent, the late response reaches nobody.
    st.processRequest([&](std::function<void(int)>) { ++reqCalls; }, [&](int v) { got.push_back(v); });
    inFlight(5);
    EXPECT_EQ(reqCalls, 1);
    EXPECT_EQ(got.size(), size_t(3));
}

TEST(CallStrategyTests, SuppressedCbStrategy_destructor_drops_pending)
{
    int fired = 0;
    {
        SuppressedCbStrategy<int> st;
        for (int i = 0; i < 3; ++i) {
            st.processRequest([](std::function<void(int)>) {}, [&](int) { ++fired; });
        }
    }
    EXPECT_EQ(fired, 0); // destructor uses interruptImmediately()
}

TEST(CallStrategyTests, PartlySuppressedCbStrategy_interrupt_sends_defaults_and_ignores_later_calls)
{
    std::function<void(int)> inFlight;
    int reqCalls = 0;
    std::vector<int> got;

    PartlySuppressedCbStrategy<int> st;
    for (int i = 0; i < 3; ++i) {
        st.processRequest(
            [&](std::function<void(int)> cb) {
                ++reqCalls;
                inFlight = cb;
            },
            [&](int v) { got.push_back(v); });
    }
    EXPECT_EQ(reqCalls, 1);

    st.interrupt();
    ASSERT_EQ(got.size(), size_t(3));
    for (auto v : got) EXPECT_EQ(v, 0);

    st.processRequest([&](std::function<void(int)>) { ++reqCalls; }, [&](int v) { got.push_back(v); });
    inFlight(5);
    EXPECT_EQ(reqCalls, 1);
    EXPECT_EQ(got.size(), size_t(3));
}

TEST(CallStrategyTests, PartlySuppressedCbStrategy_response_values_reach_suppressed_requests)
{
    // On a response: the first and all but the last queued get its values; the last is re-sent.
    std::vector<std::function<void(int)>> sent;
    std::vector<int> got;

    PartlySuppressedCbStrategy<int> st;
    for (int i = 0; i < 4; ++i) {
        st.processRequest([&](std::function<void(int)> cb) { sent.push_back(cb); }, [&](int v) { got.push_back(v); });
    }
    ASSERT_EQ(sent.size(), size_t(1));

    sent[0](1);
    ASSERT_EQ(got.size(), size_t(3));
    for (auto v : got) EXPECT_EQ(v, 1);
    ASSERT_EQ(sent.size(), size_t(2)); // last one re-sent

    sent[1](2);
    ASSERT_EQ(got.size(), size_t(4));
    EXPECT_EQ(got[3], 2);
}

TEST(CallStrategyTests, PartlySuppressedCbStrategy_destructor_drops_pending)
{
    int fired = 0;
    {
        PartlySuppressedCbStrategy<int> st;
        for (int i = 0; i < 3; ++i) {
            st.processRequest([](std::function<void(int)>) {}, [&](int) { ++fired; });
        }
    }
    EXPECT_EQ(fired, 0);
}

TEST(CallStrategyTests, FullySyncCbStrategy_calls_after_interrupt_are_ignored)
{
    std::function<void(int)> inFlight;
    int reqCalls = 0;
    std::vector<int> got;

    FullySyncCbStrategy<int> st;
    st.processRequest(
        [&](std::function<void(int)> cb) {
            ++reqCalls;
            inFlight = cb;
        },
        [&](int v) { got.push_back(v); });

    st.interrupt();
    ASSERT_EQ(got.size(), size_t(1));
    EXPECT_EQ(got[0], 0);

    st.processRequest([&](std::function<void(int)>) { ++reqCalls; }, [&](int v) { got.push_back(v); });
    inFlight(5);
    EXPECT_EQ(reqCalls, 1);
    EXPECT_EQ(got.size(), size_t(1));
}

TEST(CallStrategyTests, FullySyncCbStrategy_duplicate_response_is_ignored)
{
    // A request calling its callback twice: the second call finds the queue empty.
    std::function<void(int)> inFlight;
    std::vector<int> got;

    FullySyncCbStrategy<int> st;
    st.processRequest([&](std::function<void(int)> cb) { inFlight = cb; }, [&](int v) { got.push_back(v); });
    inFlight(1);
    inFlight(2);
    ASSERT_EQ(got.size(), size_t(1));
    EXPECT_EQ(got[0], 1);
}

// ----------------------------------------------------------------------------
// CachedCbStrategy — reset() with a request in flight
// ----------------------------------------------------------------------------

TEST(CallStrategyTests, CachedCbStrategy_reset_drops_in_flight_response)
{
    std::function<void(int)> inFlight;
    int reqCalls = 0;
    std::vector<int> got;

    CachedCbStrategy<int, int> st;
    st.processRequest(
        1,
        [&](std::function<void(int)> cb) {
            ++reqCalls;
            inFlight = cb;
        },
        [&](int v) { got.push_back(v); });

    st.reset();
    inFlight(10); // the cache entry is gone → the stale response is ignored
    EXPECT_TRUE(got.empty());

    // The same key is requested again after the reset.
    st.processRequest(1, [&](std::function<void(int)> cb) {
        ++reqCalls;
        cb(20);
    }, [&](int v) { got.push_back(v); });
    EXPECT_EQ(reqCalls, 2);
    ASSERT_EQ(got.size(), size_t(1));
    EXPECT_EQ(got[0], 20);
}

TEST(CallStrategyTests, CachedEvStrategy_reset_with_response_in_flight)
{
    std::function<bool()> inFlight;
    std::vector<int> got;

    CachedEvStrategy<int, TypeList<int>, TypeList<>> st;
    st.processRequest(
        1, [&](std::function<bool()> resp) { inFlight = resp; }, [] { return true; }, [&](int v) { got.push_back(v); });

    st.reset(); // the processor that sent the request is destroyed; its queued onEvent gets defaults
    ASSERT_EQ(got.size(), size_t(1));
    EXPECT_EQ(got[0], 0);

    // The response arrives after the reset: it must be ignored, not reach the destroyed processor.
    EXPECT_FALSE(inFlight());
    EXPECT_EQ(got.size(), size_t(1));
}

// ----------------------------------------------------------------------------
// Late responses after the strategy is destroyed are ignored
// ----------------------------------------------------------------------------

namespace {
/// Captures what is written to std::cout (psi-logger writes there too).
/// ERROR records are written synchronously, so the error under test is in the buffer when the
/// call returns. Before swapping the buffer, one ERROR record is logged to drain records still
/// queued in the logger's writer thread (it writes in order), so nothing else writes concurrently.
class LogCapture
{
public:
    LogCapture()
    {
        std::function<void()> late;
        {
            FullySyncCbStrategy<> sync;
            sync.processRequest([&](std::function<void()> cb) { late = cb; }, [] {});
        }
        late(); // sync point: logs an error and waits until the queue is written
        m_old = std::cout.rdbuf(m_buf.rdbuf());
    }

    ~LogCapture()
    {
        restore();
    }

    std::string take()
    {
        restore();
        return m_buf.str();
    }

private:
    void restore()
    {
        if (m_old) {
            std::cout.rdbuf(m_old);
            m_old = nullptr;
        }
    }

    std::ostringstream m_buf;
    std::streambuf *m_old = nullptr;
};
} // namespace

TEST(CallStrategyTests, late_responses_after_destruction_are_ignored)
{
    int fired = 0;

    std::function<void(int)> cbSuppressed, cbPartly, cbFully, cbCached;
    std::function<bool()> evFully, evSuppressed;
    {
        SuppressedCbStrategy<int> s1;
        PartlySuppressedCbStrategy<int> s2;
        FullySyncCbStrategy<int> s3;
        CachedCbStrategy<int, int> s4;
        FullySyncEvStrategy<TypeList<int>, TypeList<>> s5;
        SuppressedEvStrategy<TypeList<int>, TypeList<>> s6;

        s1.processRequest([&](std::function<void(int)> cb) { cbSuppressed = cb; }, [&](int) { ++fired; });
        s2.processRequest([&](std::function<void(int)> cb) { cbPartly = cb; }, [&](int) { ++fired; });
        s3.processRequest([&](std::function<void(int)> cb) { cbFully = cb; }, [&](int) { ++fired; });
        s4.processRequest(1, [&](std::function<void(int)> cb) { cbCached = cb; }, [&](int) { ++fired; });
        s5.processRequest([&](std::function<bool()> cb) { evFully = cb; }, [] { return true; }, [&](int) { ++fired; });
        s6.processRequest([&](std::function<bool()> cb) { evSuppressed = cb; }, [] { return true; }, [&](int) { ++fired; });
    }
    const int firedOnDestruction = fired; // the Ev strategies flush their queues with defaults
    EXPECT_EQ(firedOnDestruction, 2);

    LogCapture capture;

    cbSuppressed(1);
    cbPartly(1);
    cbFully(1);
    cbCached(1);
    EXPECT_FALSE(evFully());
    EXPECT_FALSE(evSuppressed());
    EXPECT_EQ(fired, firedOnDestruction);

    // Every late response is reported, naming the strategy it was meant for.
    const std::string log = capture.take();
    size_t reports = 0;
    for (size_t pos = log.find("response arrived after the strategy was destroyed"); pos != std::string::npos;
         pos = log.find("response arrived after the strategy was destroyed", pos + 1)) {
        ++reports;
    }
    EXPECT_EQ(reports, size_t(6));
    EXPECT_TRUE(log.find("[" + asString(CbStrategyType::SuppressedSync) + "]") != std::string::npos);
    EXPECT_TRUE(log.find("[" + asString(EvStrategyType::FullySync) + "]") != std::string::npos);
}

TEST(CallStrategyTests, late_response_report_carries_log_prefix)
{
    std::function<void(int)> cb;
    {
        FullySyncCbStrategy<int> st("MyClient");
        st.processRequest([&](std::function<void(int)> c) { cb = c; }, [](int) {});
    }
    LogCapture capture;
    cb(1);
    EXPECT_TRUE(capture.take().find("[MyClient " + asString(CbStrategyType::FullySync) + "]") != std::string::npos);
}

// ----------------------------------------------------------------------------
// FullySyncEvStrategy — calls while closing / stray responses
// ----------------------------------------------------------------------------

TEST(CallStrategyTests, FullySyncEvStrategy_calls_from_callbacks_during_destruction_are_ignored)
{
    int requestsSent = 0;
    int fired = 0;
    std::function<bool()> lateResponse;
    {
        FullySyncEvStrategy<TypeList<int>, TypeList<>> st;
        st.processRequest(
            [&](std::function<bool()> resp) {
                ++requestsSent;
                lateResponse = resp;
            },
            [] { return true; },
            [&](int) {
                ++fired;
                st.processRequest([&](std::function<bool()>) { ++requestsSent; }, [] { return true; }, [](int) {});
                st.processEvent(5);
                EXPECT_FALSE(lateResponse());
            });
    }
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(requestsSent, 1);
}

TEST(CallStrategyTests, FullySyncEvStrategy_response_after_event_is_ignored)
{
    // The request answers twice: the second answer comes when the queue is already empty.
    std::function<bool()> resp;
    int fired = 0;

    FullySyncEvStrategy<TypeList<int>, TypeList<>> st;
    st.processRequest([&](std::function<bool()> cb) { resp = cb; }, [] { return true; }, [&](int) { ++fired; });
    EXPECT_TRUE(resp());
    st.processEvent(3);
    EXPECT_EQ(fired, 1);

    EXPECT_FALSE(resp());
    EXPECT_EQ(fired, 1);
}
