#pragma once

// Decides how many pictures a film can have when the computer is too slow to show all of them in time.

#include <atomic>
#include <optional>

namespace lc
{

class Lateness
{
public:
    // Takes note of how late the player was with a picture, negative if it was early, and of when it said so. Both are
    // in units of 100 nanoseconds. Returns false when leaving out pictures is not enough.
    bool Note(int64_t lag, int64_t now) noexcept;

    // How many of the pictures that no other refers to should be left out, from 0 for none to 1 for all. The player and
    // the decoder may be on different threads.
    double Share() const noexcept { return m_share; }

    // Forgets everything, for another film or after a jump.
    void Reset() noexcept;

private:
    wil::srwlock m_lock;
    std::atomic<double> m_share = 0;
    std::optional<int64_t> m_tooLateSince; // although as many as possible are left out
};

} // namespace lc
