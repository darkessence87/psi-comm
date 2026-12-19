#pragma once

#include <tuple>
#include <type_traits>

#include "psi/comm/Event.h"
#include "psi/comm/SafeCaller.h"

namespace psi::comm {

template <typename Strategy, typename EventType>
class EventAsync;

/**
 * @brief EventAsync class is used for asynchronous notification listeners:
 * `EventAsync<Strategy, Event<Args...>>`.
 *
 * notify() copies the arguments and hands the call to the strategy
 * (`strategy.asyncCall(std::function<void()>)`); the listeners are called when the strategy runs
 * it. This holds also when the event is used through a reference or pointer to `Event<Args...>`.
 * A call still waiting in the strategy when the event is destroyed does nothing.
 */
template <typename Strategy, typename... Args>
class EventAsync<Strategy, Event<Args...>> : public Event<Args...>
{
    template <typename A>
    using Param = std::conditional_t<std::is_lvalue_reference_v<A>, A, const std::remove_reference_t<A> &>;

public:
    /**
     * @brief Construct a new EventAsync object
     *
     * @param strategy reference to strategy object
     */
    EventAsync(Strategy &strategy)
        : m_guard(this)
        , m_strategy(strategy)
    {
    }

    ~EventAsync() override
    {
        m_guard.release();
    }

private:
    /// @brief A notification on its way through the strategy, with its own copy of the arguments.
    struct Call {
        const EventAsync *self;
        mutable std::tuple<std::decay_t<Args>...> values; // a listener may take a non-const reference

        void operator()() const
        {
            std::apply([this](auto &...copied) { self->Event<Args...>::deliver(copied...); }, values);
        }
    };

protected:
    /// @brief Notifies all listeners asynchronously: called by notify().
    void deliver(Param<Args>... args) const override
    {
        // The arguments are copied into the call: the caller's values are gone when it runs.
        m_strategy.asyncCall(m_guard.invoke(Call {this, std::tuple<std::decay_t<Args>...>(args...)}));
    }

    SafeCaller m_guard;
    Strategy &m_strategy;
};

} // namespace psi::comm
