#include "psi/test/psi_mock.h"

#include "psi/comm/Event.h"

#include <string>
#include <vector>

using namespace psi::comm;
using namespace psi::test;

TEST(Event_Tests, notify)
{
    Event<int> a;

    auto onEventFn = MockedFn<std::function<void(int)>>::create();

    {
        // SCOPED_TRACE("// case 1. subscription is saved");

        auto sub = a.subscribe(onEventFn->fn());
        EXPECT_CALL(onEventFn, 1).WithArgs(20);
        a.notify(20);
    }

    {
        // SCOPED_TRACE("// case 2. subscription is not saved");

        a.subscribe(onEventFn->fn());
        EXPECT_CALL(onEventFn, 0);
        a.notify(20);
    }
}

TEST(Event_Tests, event_outlives_subscription)
{
    Event<int> a;

    auto onEventFn = MockedFn<std::function<void(int)>>::create();
    auto sub = a.subscribe(onEventFn->fn());
    EXPECT_NE(sub, nullptr);

    sub.reset();

    EXPECT_CALL(onEventFn, 0);
    a.notify(20);
}

TEST(Event_Tests, subscription_outlives_event)
{
    auto a = std::make_shared<Event<int>>();

    auto onEventFn = MockedFn<std::function<void(int)>>::create();
    auto sub = a->subscribe(onEventFn->fn());
    EXPECT_NE(sub, nullptr);

    a.reset();
    sub.reset();
}

TEST(Event_Tests, subscribe)
{
    Event<int> a;

    auto onEventFn = MockedFn<std::function<void(int)>>::create();
    auto sub = a.subscribe(onEventFn->fn());
    EXPECT_NE(sub, nullptr);
}

// An rvalue argument must reach every listener intact: it used to be forwarded (moved) into the
// first listener, so the next ones got a moved-from (empty) string.
TEST(Event_Tests, rvalue_argument_reaches_all_listeners)
{
    Event<std::string> a;
    std::string got1, got2;
    auto sub1 = a.subscribe([&got1](std::string s) { got1 = std::move(s); });
    auto sub2 = a.subscribe([&got2](std::string s) { got2 = std::move(s); });

    a.notify(std::string("a string long enough to live on the heap"));

    EXPECT_EQ(got1, std::string("a string long enough to live on the heap"));
    EXPECT_EQ(got2, std::string("a string long enough to live on the heap"));
}

// More listeners than fit in notify()'s on-stack snapshot, and one removed from inside a reaction.
TEST(Event_Tests, many_listeners_and_unsubscribe_in_reaction)
{
    Event<int> a;
    constexpr int N = 20;
    int calls = 0;
    std::vector<Subscription> subs;
    for (int i = 0; i < N; ++i) {
        subs.push_back(a.subscribe([&calls, &subs, i](int) {
            ++calls;
            if (i == 0) {
                subs[N - 1].reset(); // the last listener goes away during this notification
            }
        }));
    }

    a.notify(1);
    EXPECT_EQ(calls, N - 1);

    calls = 0;
    a.notify(1);
    EXPECT_EQ(calls, N - 1);
}

#include <memory>
#include <stdexcept>

TEST(Event_Tests, listeners_are_called_in_the_order_they_subscribed_also_after_removals)
{
    Event<int> event;
    std::vector<int> order;
    std::vector<Subscription> subs;
    for (int i = 0; i < 40; ++i) {
        subs.emplace_back(event.subscribe([&order, i](int) { order.push_back(i); }));
    }
    // most of them go: the list is cleaned up on the way
    for (int i = 0; i < 40; ++i) {
        if (i % 5 != 2) {
            subs[size_t(i)].reset();
        }
    }
    subs.emplace_back(event.subscribe([&order](int) { order.push_back(100); }));

    event.notify(1);
    const std::vector<int> expected = {2, 7, 12, 17, 22, 27, 32, 37, 100};
    EXPECT_TRUE(order == expected);
}

TEST(Event_Tests, reaction_may_drop_its_own_subscription_and_keep_running)
{
    Event<int> event;
    Subscription sub;
    auto payload = std::make_shared<int>(41);
    std::weak_ptr<int> watch = payload;
    int result = 0;
    sub = event.subscribe([&sub, &result, payload = std::move(payload)](int v) {
        sub.reset();          // the subscription is gone...
        result = *payload + v; // ...and what the reaction captured is still there
    });

    event.notify(1);
    EXPECT_EQ(result, 42);
    // once the notification is over, the function and its captures are destroyed
    EXPECT_TRUE(watch.expired());

    event.notify(1);
    EXPECT_EQ(result, 42);
}

TEST(Event_Tests, captures_are_released_when_the_subscription_is_dropped)
{
    Event<int> event;
    auto payload = std::make_shared<int>(1);
    std::weak_ptr<int> watch = payload;
    auto sub = event.subscribe([payload = std::move(payload)](int) {});
    auto other = event.subscribe([](int) {});
    EXPECT_FALSE(watch.expired());
    sub.reset();
    EXPECT_TRUE(watch.expired());
}

TEST(Event_Tests, a_listener_removed_by_an_earlier_reaction_is_not_called)
{
    Event<int> event;
    int first = 0;
    int second = 0;
    Subscription sub2;
    auto sub1 = event.subscribe([&](int) {
        ++first;
        sub2.reset();
    });
    sub2 = event.subscribe([&](int) { ++second; });

    event.notify(1);
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 0);
}

TEST(Event_Tests, a_listener_subscribed_in_a_reaction_is_called_from_the_next_notification)
{
    Event<int> event;
    int added = 0;
    std::vector<Subscription> later;
    auto sub = event.subscribe([&](int) {
        // many, so that the list of listeners has to grow while it is walked
        for (int i = 0; i < 100; ++i) {
            later.emplace_back(event.subscribe([&added](int) { ++added; }));
        }
    });

    event.notify(1);
    EXPECT_EQ(added, 0);
    sub.reset();
    event.notify(1);
    EXPECT_EQ(added, 100);
}

TEST(Event_Tests, reaction_may_destroy_the_event)
{
    auto event = std::make_unique<Event<int>>();
    int first = 0;
    int second = 0;
    auto sub1 = event->subscribe([&](int) {
        ++first;
        event.reset();
    });
    auto sub2 = event->subscribe([&](int) { ++second; });

    event->notify(1);
    EXPECT_EQ(first, 1);
    // nobody is called on behalf of an event that no longer exists
    EXPECT_EQ(second, 0);
    sub1.reset();
    sub2.reset();
}

TEST(Event_Tests, reaction_may_notify_the_same_event)
{
    Event<int> event;
    std::vector<int> seen;
    Subscription inner;
    auto sub = event.subscribe([&](int v) {
        seen.push_back(v);
        if (v == 1) {
            inner.reset(); // removed while two notifications are in progress
            event.notify(2);
        }
    });
    inner = event.subscribe([&](int v) { seen.push_back(v * 10); });

    event.notify(1);
    const std::vector<int> expected = {1, 2};
    EXPECT_TRUE(seen == expected);

    seen.clear();
    event.notify(3);
    const std::vector<int> expectedAfter = {3};
    EXPECT_TRUE(seen == expectedAfter);
}

TEST(Event_Tests, event_works_after_a_reaction_threw)
{
    Event<int> event;
    int calls = 0;
    Subscription thrower = event.subscribe([&](int v) {
        if (v == 1) {
            thrower.reset();
            throw std::runtime_error("reaction failed");
        }
    });
    auto sub = event.subscribe([&](int) { ++calls; });

    bool thrown = false;
    try {
        event.notify(1);
    } catch (const std::runtime_error &) {
        thrown = true;
    }
    EXPECT_TRUE(thrown);

    event.notify(2);
    EXPECT_EQ(calls, 1);
    auto again = event.subscribe([&](int) { ++calls; });
    event.notify(2);
    EXPECT_EQ(calls, 3);
}

TEST(Event_Tests, arguments_by_reference_reach_the_listener_as_they_are)
{
    Event<int &, const std::string &> event;
    auto sub = event.subscribe([](int &counter, const std::string &text) { counter += int(text.size()); });
    auto sub2 = event.subscribe([](int &counter, const std::string &) { counter *= 2; });

    int counter = 1;
    event.notify(counter, std::string("abcd"));
    EXPECT_EQ(counter, 10);
}
