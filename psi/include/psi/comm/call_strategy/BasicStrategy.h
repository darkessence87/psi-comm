
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include "TemplateHelpers.h"
#include "cb/CbStrategyType.h"
#include "ev/EvStrategyType.h"

#ifdef PSI_LOGGER
#include "psi/logger/Logger.h"
#else
#include <iostream>
#include <sstream>
#define LOG_INFO(x)                                                                                                    \
    do {                                                                                                               \
        std::ostringstream os;                                                                                         \
        os << x;                                                                                                       \
        std::cout << os.str() << std::endl;                                                                            \
    } while (0)
#endif

#ifndef LOG_ERROR_STATIC
#include <iostream>
#include <sstream>
#define LOG_ERROR_STATIC(x)                                                                                                do {                                                                                                                       std::ostringstream os;                                                                                                 os << x;                                                                                                               std::cout << os.str() << std::endl;                                                                                } while (0)
#endif

namespace psi::comm {

class BasicStrategy
{
public:
    BasicStrategy(const std::string &strategyName, const std::string &logPrefix)
        : m_strategyName(strategyName)
        , m_logPrefix(logPrefix)
        , m_lifetimeLabel(std::make_shared<const std::string>(
              "[" + (logPrefix.empty() ? strategyName : logPrefix + " " + strategyName) + "]"))
    {
    }

protected:
    /// @brief Logs when the strategy was given a log prefix. Takes a view: a literal costs nothing
    /// when logging is off (a std::string parameter allocated for every longer message).
    void logInfo(std::string_view msg)
    {
        if (!m_logPrefix.empty()) {
            LOG_INFO("[" << m_logPrefix << " " << m_strategyName << "] " << msg);
        }
    }

    /**
     * @brief Guard for the callbacks a strategy hands out to callers.
     * A response that arrives after the strategy is destroyed finds the guard expired
     * instead of touching freed memory, and the broken call sequence is logged as an error.
     */
    struct LifetimeGuard {
        std::weak_ptr<void> alive;
        std::shared_ptr<const std::string> label;

        bool expired() const
        {
            if (!alive.expired()) {
                return false;
            }
            LOG_ERROR_STATIC(*label << " response arrived after the strategy was destroyed. Ignore.");
            return true;
        }
    };

    LifetimeGuard lifetimeGuard() const
    {
        return LifetimeGuard {m_lifetime, m_lifetimeLabel};
    }

protected:
    const std::string m_strategyName;
    const std::string m_logPrefix;
    std::recursive_mutex m_mutex;

private:
    const std::shared_ptr<void> m_lifetime = std::make_shared<char>(0);
    const std::shared_ptr<const std::string> m_lifetimeLabel;

private:
    BasicStrategy(BasicStrategy &) = delete;
    BasicStrategy &operator=(BasicStrategy &) = delete;
};

template <CbStrategyType, typename CbArgs, typename InputComparable = int>
class CbStrategy;

template <EvStrategyType, typename EvArgs, typename CbArgs, typename InputArgs = TypeList<>>
class EvStrategy;

} // namespace psi::comm
