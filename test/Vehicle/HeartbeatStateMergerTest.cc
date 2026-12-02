#include "HeartbeatStateMergerTest.h"

#include <array>

#include <QtCore/QList>
#include <QtTest/QTest>

#include "HeartbeatStateMerger.h"

namespace {

struct HeartbeatMergeTestState
{
    uint8_t baseMode;
    uint32_t customMode;

    bool operator==(const HeartbeatMergeTestState&) const = default;
};

struct HeartbeatMergeTestEvent
{
    qint64 nowMs;
    int link;
    HeartbeatMergeTestState state;
    bool accepted = true;
};

using HeartbeatMergeTestEvents = QList<HeartbeatMergeTestEvent>;
using HeartbeatMergeTestStates = QList<HeartbeatMergeTestState>;

}  // namespace

void HeartbeatStateMergerTest::_accept_data()
{
    QTest::addColumn<HeartbeatMergeTestEvents>("events");

    constexpr HeartbeatMergeTestState modeA{1, 10};
    constexpr HeartbeatMergeTestState modeB{1, 20};
    constexpr HeartbeatMergeTestState modeC{1, 30};
    constexpr HeartbeatMergeTestState armedA{129, 10};

    QTest::newRow("first-state") << HeartbeatMergeTestEvents{{0, 0, {0, 0}}};
    QTest::newRow("same-state-on-source") << HeartbeatMergeTestEvents{
        {0, 0, modeA}, {10, 0, modeB}, {20, 0, modeB}, {30, 1, modeA, false}, {40, 0, modeA}};
    QTest::newRow("same-state-on-other-link") << HeartbeatMergeTestEvents{
        {0, 0, modeA}, {10, 0, modeB}, {20, 1, modeB}, {30, 1, modeA, false}, {40, 0, modeA}};
    QTest::newRow("stale-mode-on-other-link")
        << HeartbeatMergeTestEvents{{0, 0, modeA}, {10, 0, modeB}, {20, 1, modeA, false}};
    QTest::newRow("stale-armed-bit-on-other-link")
        << HeartbeatMergeTestEvents{{0, 0, modeA}, {10, 0, armedA}, {20, 1, modeA, false}};
    QTest::newRow("revert-on-source") << HeartbeatMergeTestEvents{{0, 0, modeA}, {10, 0, modeB}, {20, 0, modeA}};
    QTest::newRow("expires-at-skew") << HeartbeatMergeTestEvents{
        {0, 0, modeA}, {100, 0, modeB}, {2099, 1, modeA, false}, {2100, 1, modeA}};
    QTest::newRow("expires-after-skew") << HeartbeatMergeTestEvents{{0, 0, modeA}, {100, 0, modeB}, {2101, 1, modeA}};
    QTest::newRow("two-replaced-states") << HeartbeatMergeTestEvents{
        {0, 0, modeA}, {10, 0, modeB}, {20, 0, modeC}, {30, 1, modeA, false}, {40, 1, modeB, false}};
    QTest::newRow("new-state-on-other-link")
        << HeartbeatMergeTestEvents{{0, 0, modeA}, {10, 0, modeB}, {20, 1, modeC}, {30, 0, modeB, false}};
    QTest::newRow("one-link-only") << HeartbeatMergeTestEvents{
        {0, 0, modeA}, {10, 0, modeB}, {20, 0, modeC}, {30, 0, modeA}, {40, 0, armedA}, {50, 0, modeA}, {60, 0, modeB}};

    HeartbeatMergeTestEvents rapidChanges;
    for (uint32_t mode = 0; mode <= 9; ++mode) {
        rapidChanges.append({mode, 0, {1, mode}});
    }
    rapidChanges.append({10, 1, {1, 1}, false});
    rapidChanges.append({11, 1, {1, 8}, false});
    rapidChanges.append({12, 1, {1, 0}});
    QTest::newRow("bounded-history") << rapidChanges;
}

void HeartbeatStateMergerTest::_accept()
{
    QFETCH(HeartbeatMergeTestEvents, events);

    const std::array<int, 2> links{};
    HeartbeatStateMerger merger;
    for (const auto& event : events) {
        const auto& [nowMs, link, state, accepted] = event;
        QVERIFY2(merger.accept(&links[link], state.baseMode, state.customMode, nowMs) == accepted,
                 qPrintable(QStringLiteral("Unexpected decision at %1 ms").arg(nowMs)));
    }
}

void HeartbeatStateMergerTest::_replay_data()
{
    QTest::addColumn<HeartbeatMergeTestEvents>("events");
    QTest::addColumn<HeartbeatMergeTestStates>("expectedApplied");

    constexpr HeartbeatMergeTestState manual{193, 0};
    constexpr HeartbeatMergeTestState automatic{137, 10};
    QTest::newRow("15:04:58") << HeartbeatMergeTestEvents{
        {0, 1, automatic},
        {490, 0, automatic},
        {1072, 0, manual},
        {1501, 1, automatic, false},
        {1518, 0, manual},
        {2197, 1, manual},
    } << HeartbeatMergeTestStates{automatic, manual};
    QTest::newRow("15:05:50") << HeartbeatMergeTestEvents{
        {0, 1, manual},
        {566, 0, manual},
        {786, 0, automatic},
        {922, 1, manual, false},
        {1072, 1, automatic},
        {1587, 0, automatic},
        {2323, 1, automatic},
    } << HeartbeatMergeTestStates{manual, automatic};
    QTest::newRow("15:09:43") << HeartbeatMergeTestEvents{
        {0, 0, manual},
        {311, 1, manual},
        {1019, 0, manual},
        {1243, 0, automatic},
        {1412, 1, manual, false},
        {1413, 1, automatic},
        {2000, 0, automatic},
        {2580, 1, automatic},
    } << HeartbeatMergeTestStates{manual, automatic};
}

void HeartbeatStateMergerTest::_replay()
{
    QFETCH(HeartbeatMergeTestEvents, events);
    QFETCH(HeartbeatMergeTestStates, expectedApplied);

    const std::array<int, 2> links{};
    HeartbeatStateMerger merger;
    HeartbeatMergeTestStates applied;
    HeartbeatMergeTestStates unfiltered;
    for (const auto& event : events) {
        const auto& state = event.state;
        const bool accepted = merger.accept(&links[event.link], state.baseMode, state.customMode, event.nowMs);
        QCOMPARE(accepted, event.accepted);
        if (accepted && (applied.isEmpty() || applied.last() != state)) {
            applied.append(state);
        }
        if (unfiltered.isEmpty() || unfiltered.last() != state) {
            unfiltered.append(state);
        }
    }

    QCOMPARE(applied, expectedApplied);
    QCOMPARE(applied.size(), 2);
    QCOMPARE(unfiltered, (HeartbeatMergeTestStates{expectedApplied.first(), expectedApplied.last(),
                                                   expectedApplied.first(), expectedApplied.last()}));
    QCOMPARE(unfiltered.size(), 4);
}

UT_REGISTER_TEST(HeartbeatStateMergerTest, TestLabel::Unit, TestLabel::Vehicle)
