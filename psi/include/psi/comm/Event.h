#pragma once

#include <cstddef>
#include <iostream>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "psi/comm/IEvent.h"

namespace psi::comm {

/**
 * @brief Event class is used for notification listeners
 *
 * An event and its subscriptions belong to one thread at a time: notify(), subscribe() and the
 * destruction of a subscription are not synchronized with each other.
 *
 * @tparam Args list of types
 */
template <typename... Args>
class Event : public IEvent<Args...>
{
public:
    /// @brief Short alias to interface. Interface has to be provided to other clients who should only listen to event
    using Interface = IEvent<Args...>;
    using Func = typename Interface::Func;

private:
    /// @brief How notify() hands an argument on: as it is for a reference, otherwise by const reference.
    template <typename A>
    using Param = std::conditional_t<std::is_lvalue_reference_v<A>, A, const std::remove_reference_t<A> &>;

    /// @brief A listener's function. It belongs to the event, not to the subscription: a reaction
    /// may drop its own subscription, and the function it is running must outlive that.
    struct Slot {
        Func function;
        size_t index = 0;
        bool alive = true;
    };

    /// @brief The listeners of an event, in the order they subscribed.
    struct Holder {
        std::vector<Slot *> slots; ///< nullptr: unsubscribed, waiting for the next clean-up
        size_t removed = 0;        ///< nullptr and dead entries in slots
        size_t notifying = 0;      ///< notify() calls in progress (a reaction may notify again)
        bool closed = false;       ///< the event is destroyed

        ~Holder()
        {
            for (Slot *slot : slots) {
                delete slot;
            }
        }

        Slot *add()
        {
            auto *slot = new Slot();
            slot->index = slots.size();
            slots.push_back(slot);
            return slot;
        }

        void remove(Slot *slot)
        {
            if (!slot->alive) {
                return;
            }
            slot->alive = false;
            ++removed;
            if (notifying) {
                // Its function may be the one that is running right now: it is destroyed when the
                // notification is over.
                return;
            }
            slots[slot->index] = nullptr;
            delete slot; // with everything its function captured, at once
            if (removed * 2 > slots.size()) {
                cleanUp();
            }
        }

        /// @brief Drops the removed entries; the order of the others is kept.
        void cleanUp()
        {
            size_t kept = 0;
            for (Slot *slot : slots) {
                if (slot && slot->alive) {
                    slot->index = kept;
                    slots[kept++] = slot;
                } else {
                    delete slot;
                }
            }
            slots.resize(kept);
            removed = 0;
        }

        void close()
        {
            closed = true;
            for (Slot *slot : slots) {
                if (slot && slot->alive) {
                    slot->alive = false;
                    ++removed;
                }
            }
            if (!notifying) {
                cleanUp();
            }
        }
    };

    /// @brief Counts a notification in progress and cleans up when the outermost one is over,
    /// also when a reaction throws.
    struct Notifying {
        explicit Notifying(Holder &h)
            : holder(h)
        {
            ++holder.notifying;
        }
        ~Notifying()
        {
            if (--holder.notifying == 0 && holder.removed) {
                holder.cleanUp();
            }
        }
        Holder &holder;
    };

public:
    /**
     * @brief Listener will automatically unsubscribe from event if it is destroyed
     *
     */
    struct Listener final : Subscribable {
        /// @brief Destroys the listener and removes it from the event
        ~Listener() override
        {
            if (auto holder = m_holder.lock()) {
                holder->remove(m_slot);
            }
        }

        Listener(std::weak_ptr<Holder> holder, Slot *slot)
            : m_holder(std::move(holder))
            , m_slot(slot)
        {
        }

    private:
        std::weak_ptr<Holder> m_holder;
        Slot *m_slot;

        friend class Event<Args...>;
    };

public:
    Event()
        : m_listeners(std::make_shared<Holder>())
    {
    }

    /// @brief After this no listener is called any more, also not by a notification that is
    /// running (a reaction may destroy the event).
    ~Event() override
    {
        m_listeners->close();
    }

    Event(const Event &) = delete;
    Event &operator=(const Event &) = delete;

    /**
     * @brief Notifies all listeners, in the order they subscribed.
     * It is safe to subscribe, to remove any listener (also the one that is running) and to
     * destroy the event in a reaction. A listener subscribed in a reaction is not called by the
     * notification in progress.
     *
     * @param args values passed to every listener (each listener gets them unchanged)
     */
    void notify(auto &&...args) const
    {
        // Named, so lvalues: an rvalue argument moved into the first listener would reach the
        // next ones moved-from.
        deliver(args...);
    }

    /**
     * @brief Creates listener to event's notifications.
     *
     * @param fn function to be called on event sent
     * @return Subscription listener object, as long as listener object exists event will notify it
     */
    Subscription subscribe(const Func &fn) const override
    {
        Holder &holder = *m_listeners;
        Slot *slot = holder.add();
        try {
            slot->function = fn;
            return std::make_shared<Listener>(m_listeners, slot);
        } catch (...) {
            holder.remove(slot);
            throw;
        }
    }

    /**
     * @brief Creates listener with default reaction on event's notification.
     *
     * @return std::shared_ptr<Listener> pointer to listener object
     */
    std::shared_ptr<Listener> createListener() const
    {
        Holder &holder = *m_listeners;
        Slot *slot = holder.add();
        try {
            slot->function = [](Args...) { std::cerr << "Not implemented!" << std::endl; };
            return std::make_shared<Listener>(m_listeners, slot);
        } catch (...) {
            holder.remove(slot);
            throw;
        }
    }

protected:
    /**
     * @brief Calls the listeners. notify() ends here; EventAsync replaces it to hand the call to
     * its strategy, so an event notified through a reference to this class is asynchronous too.
     */
    virtual void deliver(Param<Args>... args) const
    {
        if (m_listeners->slots.empty()) {
            return;
        }

        // The listeners are kept alive for the notification: a reaction may destroy the event.
        const std::shared_ptr<Holder> keep = m_listeners;
        Holder &holder = *keep;
        const Notifying notifying(holder);

        // No copy of the list and nothing per listener but the call: listeners added meanwhile go
        // to the end, past count; removed ones stay in place, marked, until the notification is over.
        const size_t count = holder.slots.size();
        for (size_t i = 0; i < count; ++i) {
            Slot *slot = holder.slots[i];
            if (slot && slot->alive) {
                slot->function(args...);
            }
        }
    }

    std::shared_ptr<Holder> m_listeners;
};

} // namespace psi::comm
