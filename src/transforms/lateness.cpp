#include "pch.h"

#include "transforms/lateness.h"

namespace lc
{
namespace
{

constexpr int64_t kMillisecond = 10'000;

// Between these two, more and more pictures are left out. Nobody sees or hears how late the first one is, and few
// people the second. So a computer that is a little too slow loses a few pictures, one at a time, and one that has
// caught up shows all of them again at once. To wait before it tries that again would cost many more.
constexpr int64_t kUnnoticed = 10 * kMillisecond;
constexpr int64_t kMuch = 50 * kMillisecond;

// If a film is that late although as many as possible are left out, and stays like that, it is too much.
constexpr int64_t kTooMuch = 100 * kMillisecond;
constexpr int64_t kPatience = 1000 * kMillisecond;

} // namespace

bool Lateness::Note(int64_t lag, int64_t now) noexcept
{
    const auto lock = m_lock.lock_exclusive();
    // Whatever a player says, the difference must not be too large for a number of this size.
    const int64_t bounded = std::clamp(lag, kUnnoticed, kMuch);
    m_share = static_cast<double>(bounded - kUnnoticed) / (kMuch - kUnnoticed);
    if (lag < kTooMuch)
    {
        m_tooLateSince.reset();
        return true;
    }
    m_tooLateSince = m_tooLateSince.value_or(now);
    return now - *m_tooLateSince < kPatience;
}

void Lateness::Reset() noexcept
{
    const auto lock = m_lock.lock_exclusive();
    m_share = 0;
    m_tooLateSince.reset();
}

} // namespace lc
