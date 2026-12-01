#pragma once

#include <algorithm>
#include <array>
#include <iostream>
#include <list>
#include <vector>

#include "psi/comm/IEvent.h"

namespace psi::comm {

/**
 * @brief Event class is used for notification listeners
 * 
 * @tparam Args list of types
 */
template <typename... Args>
class Event : public IEvent<Args...>
{
public:
    /// @brief Short alias to interface. Interface has to be provided to other clients who should only listen to event
    using Interface = IEvent<Args...>;

    struct Listener;
    using WeakSubscription = std::weak_ptr<Listener>;
    using ListenersList = std::list<WeakSubscription>;
    using Func = typename Interface::Func;

    /**
     * @brief Listener will automatically unsubscribe from event if it is destroyed
     * 
     */
    struct Listener final : Subscribable {
        /// @brief Unique id of listener, in fact it is iterator of holder's list
        using Identifier = typename std::list<WeakSubscription>::reverse_iterator;

        /// @brief Constructs listener object
        /// @param holder reference to holder of all listeners
        /// @param fn function to be called whenever event is sent
        Listener(std::weak_ptr<ListenersList> holder, const Func &fn)
            : m_holder(holder)
            , m_function(fn)
        {
        }

        /// @brief Destroys the listener and removes it from holder's list
        ~Listener() override
        {
            if (auto holder = m_holder.lock()) {
                holder->erase(std::next(m_identifier).base());
            }
        }

    private:
        std::weak_ptr<ListenersList> m_holder;
        Identifier m_identifier;
        Func m_function;

        friend class Event<Args...>;
    };

public:
    Event() : m_listeners(std::make_shared<ListenersList>())
    {
    }

    ~Event() override
    {
        m_listeners->clear();
    }

    /**
     * @brief Notifies all listeners.
     * It is safe to remove listener in a reaction.
     * 
     * @param args values passed to every listener (each listener gets them unchanged)
     */
    void notify(auto&&... args) const
    {
        // Listeners may subscribe or unsubscribe from inside a reaction, so iterate a snapshot.
        // The snapshot lives on the stack for up to INLINE_LISTENERS listeners: copying the
        // std::list itself cost one heap node per listener on every notification.
        const auto &listeners = *m_listeners;
        const size_t count = listeners.size();
        if (count == 0) {
            return;
        }

        std::array<WeakSubscription, INLINE_LISTENERS> inlineSnapshot;
        std::vector<WeakSubscription> heapSnapshot;
        WeakSubscription *snapshot = inlineSnapshot.data();
        if (count > INLINE_LISTENERS) {
            heapSnapshot.assign(listeners.begin(), listeners.end());
            snapshot = heapSnapshot.data();
        } else {
            std::copy(listeners.begin(), listeners.end(), inlineSnapshot.begin());
        }

        for (size_t i = 0; i < count; ++i) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
            auto ptr = snapshot[i].lock(); // i < count == size of the snapshot in use
#pragma clang diagnostic pop
            if (ptr) {
                // Passed as lvalues, never forwarded: an rvalue argument moved into the first
                // listener would reach the next ones moved-from.
                ptr->m_function(args...);
            }
        }
    }

    /**
     * @brief Creates listener to event's notifications.
     * 
     * @param fn function to be called on event sent
     * @return Subscription listener object, as long as listener object exists event will notify it
     */
    Subscription subscribe(const Func &fn) const override
    {
        auto listener = createListener();
        listener->m_function = fn;
        return std::dynamic_pointer_cast<Subscribable>(listener);
    }

    /**
     * @brief Creates listener with default reaction on event's notification.
     * Listener's reaction must be replaced later by client.
     * 
     * @return std::shared_ptr<Listener> pointer to listener object
     */
    std::shared_ptr<Listener> createListener() const
    {
        auto listener =
            std::make_shared<Listener>(m_listeners, [](Args &&...) { std::cerr << "Not implemented!" << std::endl; });
        m_listeners->emplace_back(listener);
        listener->m_identifier = m_listeners->rbegin();
        return listener;
    }

protected:
    /// @brief Listeners snapshotted on the stack by notify(); more spill to the heap.
    static constexpr size_t INLINE_LISTENERS = 8;

    std::shared_ptr<ListenersList> m_listeners;
};

} // namespace psi::comm
