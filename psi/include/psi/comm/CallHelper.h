#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <stdint.h>
#include <vector>

namespace psi::comm::call_helper {

/// @brief Unique identifier assigned to each request in a batch.
using RequestId = uint64_t;

/// @brief Callback invoked once with the collected results of all requests.
template <typename ResponseType>
using FinishCb = std::function<void(std::vector<ResponseType>)>;

/// @brief Per-request callback invoked with a single response value.
template <typename ResponseType>
using ResponseCb = std::function<void(const ResponseType &)>;

/// @brief Callable that performs one request and calls its ResponseCb when done.
template <typename ResponseType>
using RequestFn = std::function<void(ResponseCb<ResponseType>)>;

/**
 * @brief Wraps a single RequestFn for use in a batch.
 *
 * @tparam ResponseType Type of the value produced by the request.
 */
template <typename ResponseType>
struct Request final {
    /**
     * @brief Construct a Request from a callable.
     * @param f Callable that performs the operation and invokes its callback on completion.
     */
    Request(RequestFn<ResponseType> f)
        : fn(f)
    {
    }
    RequestFn<ResponseType> fn; ///< The underlying request callable.
};

/// @brief Shared ownership handle to a Request.
template <typename T>
using RequestPtr = std::shared_ptr<Request<T>>;

/// @brief Ordered list of requests to be processed as a batch.
template <typename T>
using Requests = std::vector<RequestPtr<T>>;

namespace detail {

/// @brief What the requests of one batch share: one allocation for the whole batch.
template <typename ResponseType, typename MutexType>
struct Batch {
    Batch(size_t count, FinishCb<ResponseType> &&cb)
        : responses(count)
        , left(count)
        , finishCb(std::move(cb))
    {
    }

    /// @brief Stores the response of request @p index; with the last one, calls the final callback.
    void onResponse(size_t index, const ResponseType &response)
    {
        std::vector<ResponseType> result;
        {
            std::lock_guard<MutexType> lock(mtx);
            if (left == 0) {
                return; // a request answered twice after the batch is finished
            }
            responses[index] = response;
            if (--left != 0) {
                return;
            }
            result = std::move(responses);
        }
        // Outside the lock: finishCb may start new work that reports back here.
        finishCb(std::move(result));
    }

    MutexType mtx;
    std::vector<ResponseType> responses; ///< in the order of the requests
    size_t left;
    FinishCb<ResponseType> finishCb;
};

/// @brief For runAll(): everything happens on the caller's terms, nothing to lock.
struct NoMutex {
    void lock()
    {
    }
    void unlock()
    {
    }
};

} // namespace detail

/**
 * @brief This function processes provided list of requests in a sequence.
 * Requests are functions with own callback.
 * Final callback will be called only after callbacks for all requestes are called;
 * it gets the responses in the order of the requests.
 * 
 * @tparam ResponseType type of response. In fact, type of value sent in callbacks
 * @param requests list of requests
 * @param finishCb final callback to be called after all requests' callbacks are called
 */
template <typename ResponseType>
void runAll(const Requests<ResponseType> &requests, FinishCb<ResponseType> finishCb)
{
    if (requests.empty()) {
        finishCb(std::vector<ResponseType>());
        return;
    }

    auto batch = std::make_shared<detail::Batch<ResponseType, detail::NoMutex>>(requests.size(), std::move(finishCb));

    size_t index = 0;
    for (const auto &req : requests) {
        req->fn([batch, index](const ResponseType &response) { batch->onResponse(index, response); });
        ++index;
    }
}

/**
 * @brief This function processes provided list of requests asynchronously.
 * Requests are functions with own callback.
 * Final callback will be called only after callbacks for all requestes are called;
 * it gets the responses in the order of the requests.
 * 
 * @tparam Strategy type of class implements asyncronous calls
 * @tparam ResponseType type of response. In fact, type of value sent in callbacks
 * @param strat object of Strategy class which invokes provided functions asynchronously
 * @param requests list of requests
 * @param finishCb final callback to be called after all requests' callbacks are called
 */
template <typename Strategy, typename ResponseType>
void runAllAsync(Strategy &strat, const Requests<ResponseType> &requests, FinishCb<ResponseType> finishCb)
{
    if (requests.empty()) {
        finishCb(std::vector<ResponseType>());
        return;
    }

    // Every slot exists before the first request is dispatched: a response may arrive on another
    // thread at once.
    auto batch = std::make_shared<detail::Batch<ResponseType, std::mutex>>(requests.size(), std::move(finishCb));

    size_t index = 0;
    for (const auto &req : requests) {
        strat.asyncCall(
            [req, batch, index]() { req->fn([batch, index](const ResponseType &response) { batch->onResponse(index, response); }); });
        ++index;
    }
}

} // namespace psi::comm::call_helper
