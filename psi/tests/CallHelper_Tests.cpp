#include "psi/test/psi_mock.h"

#include "psi/comm/CallHelper.h"

#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>

using namespace psi::comm::call_helper;
using namespace psi::test;

TEST(CallHelper_Tests, runAll)
{
    Requests<bool> requests;
    using CbType = std::function<void(bool)>;

    const size_t requestsNumber = 100;
    auto finalCb = MockedFn<CbType>::create();
    const int expectedNumberOfSuccess = 50;
    const int expectedSum = requestsNumber * 10;
    int value = 0;

    for (size_t i = 0; i < requestsNumber; ++i) {
        requests.emplace_back(RequestPtr<bool>(new Request<bool>([&, i](ResponseCb<bool> cb) {
            value += 10;
            cb(i % 2 == 0);
        })));
    }

    EXPECT_CALL(finalCb, 1).WithArgs(true);
    runAll<bool>(requests, [requestsNumber, expectedNumberOfSuccess, cb = finalCb->fn()](std::vector<bool> results) {
        ASSERT_EQ(results.size(), requestsNumber);

        int numberOfSuccess = 0;
        for (auto r : results) {
            numberOfSuccess += r ? 1 : 0;
        }
        EXPECT_EQ(numberOfSuccess, expectedNumberOfSuccess);

        cb(true);
    });

    EXPECT_EQ(expectedSum, value);
}

TEST(CallHelper_Tests, runAllAsync)
{
    class TestStrategy
    {
    public:
        TestStrategy()
        {
            m_workThread = std::thread(std::bind(&TestStrategy::onUpdate, this));
        }

        ~TestStrategy()
        {
            m_isActive = false;
            m_cond.notify_all();

            if (m_workThread.joinable()) {
                m_workThread.join();
            }
        }

        using Func = std::function<void()>;
        void asyncCall(Func &&fn)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_queue.emplace(std::forward<Func>(fn));
            m_cond.notify_one();
        }

    private:
        void onUpdate()
        {
            while (m_isActive) {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cond.wait(lock, [this]() { return !m_isActive || m_queue.size(); });

                if (m_queue.empty()) {
                    continue;
                }

                auto fn = m_queue.front();
                m_queue.pop();

                lock.unlock();

                fn();
            }
        }

    private:
        std::mutex m_mutex;
        std::condition_variable m_cond;
        std::queue<Func> m_queue;
        std::atomic<bool> m_isActive = true;
        std::thread m_workThread;
    };
    TestStrategy strategy;

    Requests<bool> requests;
    using CbType = std::function<void(bool)>;

    const size_t requestsNumber = 100;
    auto finalCb = MockedFn<CbType>::create();
    const int expectedNumberOfSuccess = 50;
    const int expectedSum = requestsNumber * 10;
    std::atomic<int> value = 0;

    for (size_t i = 0; i < requestsNumber; ++i) {
        requests.emplace_back(RequestPtr<bool>(new Request<bool>([&, i](ResponseCb<bool> cb) {
            value += 10;
            cb(i % 2 == 0);
        })));
    }

    EXPECT_CALL(finalCb, 1).WithArgs(true);
    runAllAsync<TestStrategy, bool>(strategy,
                                    requests,
                                    [requestsNumber, expectedNumberOfSuccess, cb = finalCb->fn()](std::vector<bool> results) {
                                        ASSERT_EQ(results.size(), requestsNumber);

                                        int numberOfSuccess = 0;
                                        for (auto r : results) {
                                            numberOfSuccess += r ? 1 : 0;
                                        }
                                        EXPECT_EQ(numberOfSuccess, expectedNumberOfSuccess);

                                        cb(true);
                                    });

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    EXPECT_EQ(expectedSum, value.load());
}

TEST(CallHelper_Tests, runAll_empty_requests_finishes_immediately)
{
    Requests<int> requests;
    int finished = 0;
    size_t resultSize = 1;
    runAll<int>(requests, [&](std::vector<int> results) {
        ++finished;
        resultSize = results.size();
    });
    EXPECT_EQ(finished, 1);
    EXPECT_EQ(resultSize, size_t(0));
}

TEST(CallHelper_Tests, runAllAsync_empty_requests_finishes_immediately)
{
    struct NeverCalledStrategy {
        int calls = 0;
        void asyncCall(std::function<void()> &&) { ++calls; }
    } strategy;

    Requests<int> requests;
    int finished = 0;
    size_t resultSize = 1;
    runAllAsync<NeverCalledStrategy, int>(strategy, requests, [&](std::vector<int> results) {
        ++finished;
        resultSize = results.size();
    });
    EXPECT_EQ(finished, 1);
    EXPECT_EQ(resultSize, size_t(0));
    EXPECT_EQ(strategy.calls, 0);
}

TEST(CallHelper_Tests, runAll_keeps_request_order_for_out_of_order_responses)
{
    // Responses arrive in reverse order; results must still follow the request order.
    Requests<int> requests;
    std::vector<ResponseCb<int>> pending;
    for (int i = 0; i < 3; ++i) {
        requests.emplace_back(RequestPtr<int>(new Request<int>([&](ResponseCb<int> cb) { pending.push_back(cb); })));
    }

    std::vector<int> got;
    int finished = 0;
    runAll<int>(requests, [&](std::vector<int> results) {
        ++finished;
        got = results;
    });
    ASSERT_EQ(pending.size(), size_t(3));

    pending[2](30);
    pending[1](20);
    EXPECT_EQ(finished, 0);
    pending[0](10);
    EXPECT_EQ(finished, 1);
    ASSERT_EQ(got.size(), size_t(3));
    EXPECT_EQ(got[0], 10);
    EXPECT_EQ(got[1], 20);
    EXPECT_EQ(got[2], 30);
}

TEST(CallHelper_Tests, runAllAsync_synchronous_strategy)
{
    // A strategy that runs the call in place: deterministic, finishCb runs before runAllAsync returns.
    struct InlineStrategy {
        void asyncCall(std::function<void()> &&fn) { fn(); }
    } strategy;

    Requests<int> requests;
    for (int i = 1; i <= 4; ++i) {
        requests.emplace_back(RequestPtr<int>(new Request<int>([i](ResponseCb<int> cb) { cb(i * i); })));
    }

    std::vector<int> got;
    int finished = 0;
    runAllAsync<InlineStrategy, int>(strategy, requests, [&](std::vector<int> results) {
        ++finished;
        got = results;
    });
    EXPECT_EQ(finished, 1);
    ASSERT_EQ(got.size(), size_t(4));
    EXPECT_EQ(got[0], 1);
    EXPECT_EQ(got[3], 16);
}
