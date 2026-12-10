/*
 * Scorbit SDK
 *
 * (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
 *
 * MIT License
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "rule_evaluator.h"
#include <algorithm>
#include <iterator>
#include <map>
#include <optional>

namespace scorbit {
namespace detail {
namespace achievements {

namespace {

const RuleProgress *baselineEntry(const EvaluationContext &context, size_t index)
{
    if (!context.baseline) {
        return nullptr;
    }
    const auto it = context.baseline->rules.find(index);
    return it == context.baseline->rules.end() ? nullptr : &it->second;
}

/** The observed value an author would call "best" for @p rule: what the predicate looks for. */
int64_t bestValue(const std::vector<int64_t> &values, const Rule &rule)
{
    switch (rule.comparison) {
    case Comparison::Ge:
        return *std::ranges::max_element(values);
    case Comparison::Le:
        return *std::ranges::min_element(values);
    case Comparison::Eq:
    case Comparison::Ne:
        break;
    }
    const auto it = std::ranges::find_if(
            values, [&](int64_t v) { return satisfies(v, rule.comparison, rule.target); });
    return it != values.end() ? *it : values.back();
}

/**
 * Resolves an observation rule from this session's observed @p values, merged for an `unlimited`
 * window with the claim-time best value and verdict.
 */
RuleProgress resolveObservation(std::vector<int64_t> values, const Rule &rule,
                                const RuleProgress *baseline)
{
    bool satisfied = std::ranges::any_of(
            values, [&](int64_t v) { return satisfies(v, rule.comparison, rule.target); });

    if (baseline) {
        values.push_back(baseline->value);
        satisfied = satisfied || baseline->satisfied
                 || satisfies(baseline->value, rule.comparison, rule.target);
    }

    if (values.empty()) {
        // Never happened means zero; a qualifier with nothing to qualify is unsatisfied
        return RuleProgress {0,
                             !isQualifier(rule.type) && satisfies(0, rule.comparison, rule.target)};
    }

    return RuleProgress {bestValue(values, rule), satisfied};
}

RuleProgress resolveAccumulator(int64_t value, const Rule &rule)
{
    return RuleProgress {value, satisfies(value, rule.comparison, rule.target)};
}

/** What one activation measured for an observation rule, and whether it is still running. */
struct ActivationValue {
    int64_t value {0};
    bool open {false};
};

/**
 * An observation rule measured once per activation, `MODE_SCORE` or `TIMER_MODE` (§5.4.1, §5.5).
 * `GE` also observes a running activation, whose value only grows. `LE`, `EQ` and `NE` judge closed
 * ones only: while the window holds running activations and nothing closed, neither this session
 * nor a stored observation, they have no verdict rather than the `0` of a mode that never ran.
 */
std::optional<RuleProgress> resolveActivations(const std::vector<ActivationValue> &activations,
                                               const Rule &rule, const RuleProgress *baseline)
{
    std::vector<int64_t> values;
    for (const auto &a : activations) {
        if (rule.comparison == Comparison::Ge || !a.open) {
            values.push_back(a.value);
        }
    }
    if (values.empty() && !activations.empty() && !baseline) {
        return std::nullopt;
    }
    return resolveObservation(std::move(values), rule, baseline);
}

/** The facts @p query finds for each entry of @p rule's any-of list, together (§5.4). */
template<typename Query>
auto acrossList(const Rule &rule, Query query)
{
    decltype(query(std::string {})) rv;
    for (const auto &entry : rule.anyOf) {
        auto facts = query(entry);
        rv.insert(rv.end(), std::make_move_iterator(facts.begin()),
                  std::make_move_iterator(facts.end()));
    }
    return rv;
}

const CalendarData NO_CALENDAR {};

/**
 * The `CALENDAR` rules of @p definition, judged with the session's calendar and only at instants
 * its clock vouched for.
 */
CalendarMatcher calendarOf(const Definition &definition, const PlayerSession &session)
{
    std::vector<const CalendarCondition *> conditions;
    for (const auto &rule : definition.rules) {
        if (rule.type == RuleType::Calendar && rule.calendar) {
            conditions.push_back(&*rule.calendar);
        }
    }
    if (conditions.empty()) {
        return {{}, NO_CALENDAR};
    }
    return {std::move(conditions), session.calendar ? *session.calendar : NO_CALENDAR,
            session.facts.synchronisedPeriods()};
}

/** Evaluates the rules of one achievement; holds what is shared between its rules. */
class AchievementEvaluator
{
public:
    AchievementEvaluator(const Definition &definition, const EvaluationContext &context)
        : m_definition {definition}
        , m_context {context}
        , m_session {context.session}
        , m_facts {context.session.own()}
        , m_unlimited {definition.evaluation == EvaluationClass::Unlimited}
        , m_calendar {calendarOf(definition, context.session)}
    {
        for (const auto &rule : definition.rules) {
            if (rule.type == RuleType::Ball) {
                m_ballRules.push_back(&rule);
            }
        }
    }

    Evaluation evaluate() const
    {
        Evaluation evaluation;

        // Local time can't be trusted on a clock the server has not vouched for: judge none of
        // the achievement's rules, so it is neither reported nor claimed meanwhile (§5.5.2)
        if (!m_calendar.empty() && !m_session.facts.clockSynchronised()) {
            return evaluation;
        }

        for (size_t i = 0; i < m_definition.rules.size(); ++i) {
            if (auto progress = evaluateRule(i)) {
                evaluation.rules.emplace(i, *progress);
            }
        }

        evaluation.allSatisfied = evaluation.rules.size() == m_definition.rules.size()
                               && std::ranges::all_of(evaluation.rules, [](const auto &entry) {
                                      return entry.second.satisfied;
                                  });
        return evaluation;
    }

private:
    std::optional<RuleProgress> evaluateRule(size_t index) const
    {
        const auto &rule = m_definition.rules[index];
        const auto *baseline = m_unlimited ? baselineEntry(m_context, index) : nullptr;
        const int64_t carried = baseline ? baseline->value : 0;

        switch (rule.type) {
        case RuleType::Mode:
        case RuleType::ModeCompleted:
        case RuleType::ModeStack:
            return resolveAccumulator(
                    addSaturating(carried, static_cast<int64_t>(occurrences(rule).size())), rule);

        case RuleType::Event: {
            // The session's net delta first, then one clip against the stored lifetime value: a
            // value at an int64 bound must not make the result depend on the order of events
            int64_t delta = 0;
            for (const auto &op : occurrences(rule)) {
                delta = addSaturating(delta, op.value);
            }
            return resolveAccumulator(addSaturating(carried, delta), rule);
        }

        case RuleType::Session:
            // The game in progress counts from the moment play begins (§5.4)
            return resolveAccumulator(addSaturating(carried, 1), rule);

        case RuleType::Achievement:
            return prerequisite(rule);

        case RuleType::Score:
            return resolveObservation(scoreValues(), rule, baseline);

        case RuleType::ModeScore:
            return modeScore(rule, baseline);

        case RuleType::TimerSession:
            return resolveObservation({m_facts.sessionTimeMs()}, rule, baseline);

        case RuleType::TimerBall:
            return resolveObservation(durationValues(m_facts.ballDurations()), rule, baseline);

        case RuleType::TimerMode:
            return timerMode(rule, baseline);

        case RuleType::TimerBetween:
            return resolveObservation(spans(index), rule, baseline);

        case RuleType::Ball:
            return resolveObservation(qualifyingBalls(index), rule, baseline);

        case RuleType::Calendar:
            // The sessions in which something qualified, counting this one once (§5.5.2)
            return resolveAccumulator(addSaturating(carried, sessionQualifies() ? 1 : 0), rule);
        }

        return std::nullopt;
    }

    /** A ball qualifies when it satisfies every `BALL` rule; with none, every ball does. */
    bool qualifies(BallNumber ball) const
    {
        return std::ranges::all_of(m_ballRules, [ball](const Rule *rule) {
            return satisfies(ball, rule->comparison, rule->target);
        });
    }

    /**
     * Whether something that lasted over [@p startMs, @p endMs) is inside every `CALENDAR` window
     * of the achievement, under its anchor; with no `CALENDAR` rule everything is.
     */
    bool inWindows(int64_t startMs, int64_t endMs) const
    {
        if (m_calendar.empty()) {
            return true;
        }
        const bool active = m_calendar.anchor() == CalendarAnchor::Active;
        return m_calendar.qualifies({startMs, active ? std::max(endMs, startMs + 1) : startMs + 1});
    }

    /**
     * The occurrences an instant-valued rule counts: of any listed mode, on qualifying balls,
     * inside the windows.
     */
    std::vector<Occurrence> occurrences(const Rule &rule) const
    {
        std::vector<Occurrence> all;
        switch (rule.type) {
        case RuleType::Mode:
            all = acrossList(rule,
                             [this](const std::string &mode) { return m_facts.activations(mode); });
            break;
        case RuleType::ModeCompleted:
            all = acrossList(rule,
                             [this](const std::string &mode) { return m_facts.completions(mode); });
            break;
        case RuleType::ModeStack:
            all = m_session.facts.stacks(rule.stackModes, m_session.player);
            break;
        case RuleType::Event:
            all = m_facts.eventOps(rule.reference);
            break;
        default:
            return {};
        }

        std::erase_if(all, [this](const Occurrence &o) {
            return !qualifies(o.ball) || !inWindows(o.timeMs, o.endMs);
        });
        return all;
    }

    /** Sibling rules of a qualifier: every other rule, all instant-valued by construction. */
    std::vector<std::vector<Occurrence>> siblingOccurrences(size_t qualifierIndex) const
    {
        std::vector<std::vector<Occurrence>> rv;
        for (size_t i = 0; i < m_definition.rules.size(); ++i) {
            const auto &rule = m_definition.rules[i];
            if (i != qualifierIndex && isInstantValued(rule.type)) {
                rv.push_back(occurrences(rule));
            }
        }
        return rv;
    }

    /** `MODE_SCORE`'s activations of any listed mode, inside the windows. */
    std::vector<ModeRun> qualifyingRuns(const Rule &rule) const
    {
        auto runs = acrossList(rule, [this](const std::string &mode) {
            return m_session.facts.modeRuns(mode, m_session.player);
        });
        const auto running = m_session.facts.nowMs() + 1;
        std::erase_if(runs, [&](const ModeRun &run) {
            return !inWindows(run.startMs, run.endMs.value_or(running));
        });
        return runs;
    }

    /** `TIMER_MODE`'s activations of any listed mode, inside the windows. */
    std::vector<Duration> timedActivations(const Rule &rule) const
    {
        auto durations = acrossList(rule, [this](const std::string &mode) {
            return m_facts.activationDurations(mode);
        });
        std::erase_if(durations,
                      [this](const Duration &d) { return !inWindows(d.startMs, d.endMs); });
        return durations;
    }

    std::vector<int64_t> scoreValues() const
    {
        if (!m_calendar.empty()) {
            return calendarScoreValues();
        }
        if (m_unlimited) {
            // One value per session, its final score: for the session in progress, the latest
            if (const auto latest = m_facts.latestScore()) {
                return {*latest};
            }
            return {};
        }
        const auto &values = m_facts.scoreValues();
        return {values.begin(), values.end()};
    }

    /**
     * `MODE_SCORE`: one gain per activation of the mode (§5.5.1). A `GE` rule keeps the highest
     * gain any activation reached, running or not; the others judge each closed one's final gain.
     */
    std::optional<RuleProgress> modeScore(const Rule &rule, const RuleProgress *baseline) const
    {
        std::vector<ActivationValue> gains;
        for (const auto &run : qualifyingRuns(rule)) {
            gains.push_back(
                    {rule.comparison == Comparison::Ge ? run.peakGain : run.gain, run.open()});
        }
        return resolveActivations(gains, rule, baseline);
    }

    /** `TIMER_MODE`: one duration per activation of the mode (§5.5). */
    std::optional<RuleProgress> timerMode(const Rule &rule, const RuleProgress *baseline) const
    {
        std::vector<ActivationValue> durations;
        for (const auto &d : timedActivations(rule)) {
            durations.push_back({d.ms, d.open});
        }
        return resolveActivations(durations, rule, baseline);
    }

    /**
     * `ACHIEVEMENT`: held when any listed prerequisite is. Decided only from what this machine
     * was delivered: a delivered key the player holds settles it, and it is unheld only when every
     * key was delivered and none is held. Otherwise the server decides (§7.7).
     */
    std::optional<RuleProgress> prerequisite(const Rule &rule) const
    {
        bool allDelivered = true;
        for (const auto &key : rule.anyOf) {
            if (!m_context.definitions.contains(key)) {
                allDelivered = false;
            } else if (m_context.held.count(key)) {
                return resolveAccumulator(1, rule);
            }
        }
        if (!allDelivered) {
            return std::nullopt;
        }
        return resolveAccumulator(0, rule);
    }

    /**
     * `SCORE` beside a `CALENDAR` rule: the player's score on their own rows inside every window,
     * whatever the anchor, as a row is an instant; for an `unlimited` window, the last of them.
     */
    std::vector<int64_t> calendarScoreValues() const
    {
        std::vector<int64_t> rv;
        for (const auto &sample : m_facts.ownRowScores()) {
            if (m_calendar.qualifies({sample.timeMs, sample.timeMs + 1})) {
                rv.push_back(sample.score);
            }
        }
        if (m_unlimited && rv.size() > 1) {
            rv.erase(rv.begin(), rv.end() - 1);
        }
        return rv;
    }

    /**
     * Whether this session counts for the `CALENDAR` rules: some occurrence of a sibling, open or
     * closed, was inside the windows, whether or not the sibling's own predicate is met yet. With
     * no sibling, some instant of one of the player's turns was.
     */
    bool sessionQualifies() const
    {
        bool hasSibling = false;
        for (const auto &rule : m_definition.rules) {
            if (rule.type == RuleType::Calendar) {
                continue;
            }
            hasSibling = true;
            if (siblingQualifies(rule)) {
                return true;
            }
        }
        if (hasSibling) {
            return false;
        }
        return std::ranges::any_of(m_facts.turns(), [this](const TimeInterval &turn) {
            return m_calendar.qualifies(turn);
        });
    }

    bool siblingQualifies(const Rule &rule) const
    {
        switch (rule.type) {
        case RuleType::ModeScore:
            return !qualifyingRuns(rule).empty();
        case RuleType::TimerMode:
            return !timedActivations(rule).empty();
        case RuleType::Score:
            return !calendarScoreValues().empty();
        default:
            return !occurrences(rule).empty();
        }
    }

    static std::vector<int64_t> durationValues(const std::vector<Duration> &durations)
    {
        std::vector<int64_t> rv;
        rv.reserve(durations.size());
        for (const auto &d : durations) {
            rv.push_back(d.ms);
        }
        return rv;
    }

    /**
     * `TIMER_BETWEEN`: per ball, the shortest span containing an occurrence of every sibling's
     * fact, in any order. With a single sibling, the gaps between its consecutive occurrences.
     */
    std::vector<int64_t> spans(size_t index) const
    {
        const auto siblings = siblingOccurrences(index);
        if (siblings.empty()) {
            return {};
        }

        // (time, sibling) per ball span
        std::map<size_t, std::vector<std::pair<int64_t, size_t>>> byBall;
        for (size_t s = 0; s < siblings.size(); ++s) {
            for (const auto &o : siblings[s]) {
                byBall[o.span].emplace_back(o.timeMs, s);
            }
        }

        std::vector<int64_t> rv;
        for (auto &[span, events] : byBall) {
            std::ranges::sort(events);

            if (siblings.size() == 1) {
                for (size_t i = 1; i < events.size(); ++i) {
                    rv.push_back(events[i].first - events[i - 1].first);
                }
                continue;
            }

            if (auto shortest = shortestCoveringWindow(events, siblings.size())) {
                rv.push_back(*shortest);
            }
        }
        return rv;
    }

    /** Sliding window over time-sorted @p events: the shortest one covering all @p kinds. */
    static std::optional<int64_t>
    shortestCoveringWindow(const std::vector<std::pair<int64_t, size_t>> &events, size_t kinds)
    {
        std::vector<size_t> inWindow(kinds, 0);
        size_t covered = 0;
        std::optional<int64_t> best;

        for (size_t left = 0, right = 0; right < events.size(); ++right) {
            if (inWindow[events[right].second]++ == 0) {
                ++covered;
            }
            while (covered == kinds) {
                const auto width = events[right].first - events[left].first;
                best = best ? std::min(*best, width) : width;
                if (--inWindow[events[left].second] == 0) {
                    --covered;
                }
                ++left;
            }
        }
        return best;
    }

    /** `BALL`: the ball numbers of the sibling occurrences that qualified. */
    std::vector<int64_t> qualifyingBalls(size_t index) const
    {
        std::vector<int64_t> rv;
        for (const auto &occurrencesOfSibling : siblingOccurrences(index)) {
            for (const auto &o : occurrencesOfSibling) {
                rv.push_back(o.ball);
            }
        }
        return rv;
    }

    const Definition &m_definition;
    const EvaluationContext &m_context;
    const PlayerSession &m_session;
    const PlayerFacts &m_facts;
    const bool m_unlimited;
    const CalendarMatcher m_calendar;
    std::vector<const Rule *> m_ballRules;
};

} // namespace

Evaluation evaluate(const Definition &definition, const EvaluationContext &context)
{
    return AchievementEvaluator {definition, context}.evaluate();
}

} // namespace achievements
} // namespace detail
} // namespace scorbit
