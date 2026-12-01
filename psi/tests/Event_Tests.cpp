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
