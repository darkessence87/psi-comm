
#include "SuppressedCbStrategy.h"

namespace psi::comm {

template <typename... CbArgs>
CbStrategy<CbStrategyType::SuppressedSync, TypeList<CbArgs...>>::CbStrategy(const std::string &logPrefix)
    : BasicStrategy(asString(CbStrategyType::SuppressedSync), logPrefix)
{
    logInfo("CbStrategy created");
}

template <typename... CbArgs>
CbStrategy<CbStrategyType::SuppressedSync, TypeList<CbArgs...>>::~CbStrategy()
{
    interruptImmediately();

    logInfo("CbStrategy deleted");
}

template <typename... CbArgs>
void CbStrategy<CbStrategyType::SuppressedSync, TypeList<CbArgs...>>::interrupt()
{
    m_isClosing = true;

    while (!m_interruptImmediately && !m_queue.empty()) {
        m_mutex.lock();
        auto response = m_queue.front().second;
        m_queue.pop();
        m_mutex.unlock();

        logInfo("send failed response on processor interruption");
        std::tuple<CbArgs...> values;
        VariadicCaller<CbArgs...>::invoke(response, values);
    }
}

template <typename... CbArgs>
void CbStrategy<CbStrategyType::SuppressedSync, TypeList<CbArgs...>>::interruptImmediately()
{
    m_interruptImmediately = true;
    interrupt();
}

template <typename... CbArgs>
void CbStrategy<CbStrategyType::SuppressedSync, TypeList<CbArgs...>>::processRequest(RequestFunc request,
                                                                                     ResponseFunc response)
{
    if (m_isClosing) {
        return;
    }

    if (!m_queue.empty()) {
        m_queue.emplace(QueuedRequest {std::move(request), std::move(response)});
        logInfo("queued request");
        return;
    }

    logInfo("process request");

    m_queue.emplace(QueuedRequest {request, std::move(response)});
    request([this, guard = lifetimeGuard()](CbArgs... values) {
        if (guard.expired()) {
            return;
        }
        while (!m_isClosing && !m_queue.empty()) {
            logInfo("process response");

            auto resp = m_queue.front().second;
            m_queue.pop();

            resp(values...);
        }
    });
}

} // namespace psi::comm
