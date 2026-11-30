#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

#include <QtCore/QtTypes>

class HeartbeatStateMerger
{
public:
    static constexpr qint64 kSkewMs = 2000;  ///< Allow for older heartbeats still in flight on a slower link.

    /// Reject a recently replaced state from a link other than the one that delivered the applied state.
    [[nodiscard]] bool accept(const void* link, uint8_t baseMode, uint32_t customMode, qint64 nowMs);

private:
    struct State
    {
        uint8_t baseMode;
        uint32_t customMode;

        bool operator==(const State&) const = default;
    };

    struct ReplacedState
    {
        State state;
        qint64 replacedAtMs;
    };

    static constexpr std::size_t MAX_REPLACED_STATES = 8;

    std::optional<State> _appliedState;
    const void* _sourceLink = nullptr;
    std::deque<ReplacedState> _replacedStates;
};
