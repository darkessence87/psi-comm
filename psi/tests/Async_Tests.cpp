#include "psi/test/TestHelper.h"
#include "psi/test/psi_mock.h"

#include "psi/comm/AttributeAsync.h"
#include "psi/comm/EventAsync.h"

#include <functional>
#include <string>
#include <vector>

using namespace psi::comm;
using namespace psi::test;

namespace {

/// Keeps the calls until the test runs them.
struct QueueStrategy {
    void asyncCall(std::function<void()> &&fn)
    {
        queue.emplace_back(std::move(fn));
    }
    void runAll()
    {
        auto calls = std::move(queue);
        queue.clear();
        for (auto &call : calls) {
            call();
        }
    }
    std::vector<std::function<void()>> queue;
};

} // namespace

TEST(Async_Tests, EventAsync_notifies_through_the_strategy)
{
    QueueStrategy strategy;
    EventAsync<QueueStrategy, Event<int, std::string>> event(strategy);
    std::vector<std::string> got;
    auto sub = event.subscribe([&got](int n, std::string text) { got.emplace_back(std::to_string(n) + text); });

    {
        std::string temporary = "a";
        event.notify(1, temporary);
        temporary = "changed after notify";
    }
    event.notify(2, std::string("b"));
    EXPECT_EQ(got.size(), 0u);
    EXPECT_EQ(strategy.queue.size(), 2u);

    strategy.runAll();
    EXPECT_EQ(got.size(), 2u);
    if (got.size() == 2u) {
        EXPECT_EQ(got[0], std::string("1a"));
        EXPECT_EQ(got[1], std::string("2b"));
    }
}

TEST(Async_Tests, EventAsync_as_its_base_class_is_still_asynchronous)
{
    QueueStrategy strategy;
    EventAsync<QueueStrategy, Event<int>> eventAsync(strategy);
    Event<int> &event = eventAsync;
    int sum = 0;
    auto sub = event.subscribe([&sum](int v) { sum += v; });

    event.notify(5);
    EXPECT_EQ(sum, 0);
    strategy.runAll();
    EXPECT_EQ(sum, 5);
}

TEST(Async_Tests, EventAsync_destroyed_before_the_strategy_runs_the_call)
{
    QueueStrategy strategy;
    int sum = 0;
    Subscription sub;
    {
        EventAsync<QueueStrategy, Event<int>> event(strategy);
        sub = event.subscribe([&sum](int v) { sum += v; });
        event.notify(5);
    }
    strategy.runAll();
    EXPECT_EQ(sum, 0);
}

TEST(Async_Tests, AttributeAsync_notifies_through_the_strategy)
{
    QueueStrategy strategy;
    AttributeAsync<int> attribute(strategy);
    std::vector<std::pair<int, int>> got;
    auto sub = attribute.subscribe([&got](int oldValue, int newValue) { got.emplace_back(oldValue, newValue); });

    attribute.setValue(15);
    attribute.setValue(150);
    EXPECT_EQ(attribute.value(), 150);
    // the listeners hear of it only when the strategy runs the calls
    EXPECT_EQ(got.size(), 0u);
    EXPECT_EQ(strategy.queue.size(), 2u);

    strategy.runAll();
    EXPECT_EQ(got.size(), 2u);
    if (got.size() == 2u) {
        EXPECT_EQ(got[0].first, 0);
        EXPECT_EQ(got[0].second, 15);
        EXPECT_EQ(got[1].first, 15);
        EXPECT_EQ(got[1].second, 150);
    }
}
