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
#include <deque>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <tuple>
#include <utility>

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

/**
 * What one activation, ball or session measured for an observation rule, and whether it is still
 * running.
 */
struct ActivationValue {
    int64_t value {0};
    bool open {false};
};

/**
 * An observation rule measured once per activation, `MODE_SCORE` or `TIMER_MODE`, once per ball,
 * `TIMER_BALL`, or once per session, `TIMER_SESSION` (§5.4.1, §5.5). `GE` also observes a running
 * value, which only grows. `LE`, `EQ` and `NE` judge closed ones only: while the window holds
 * running ones and nothing closed, neither this session nor a stored observation, they have no
 * verdict rather than the `0` of a fact that never happened.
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

/**
 * Whether one observed @p value meets @p rule, as @ref resolveActivations judges it: one still
 * @p open only for `GE`, as its value only grows.
 */
bool meets(const Rule &rule, int64_t value, bool open)
{
    return (rule.comparison == Comparison::Ge || !open)
        && satisfies(value, rule.comparison, rule.target);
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

/**
 * What an achievement's `MODE_ACTIVATION` rule found, counting only each activation's own facts
 * (§5.5.3). Indexed by rule, like the definition.
 */
struct ActivationTally {
    /** Index of the `MODE_ACTIVATION` rule. */
    size_t index {0};

    /** Activations in which every sibling was met. */
    int64_t qualified {0};

    /** For an instant-valued sibling, the most it reached within any one activation. */
    std::vector<int64_t> best;

    /** For a `BALL` or `TIMER_BETWEEN` sibling, what it observed inside the activations. */
    std::vector<std::vector<int64_t>> observed;
};

/**
 * What an achievement's timer windows found (§5.5), counting only each window's own facts. Indexed
 * by rule, like the definition.
 */
struct WindowTally {
    /**
     * For an instant-valued sibling, its value at each instant judged inside a window; for a
     * window rule, how long its ball or session had lasted when each window first had every
     * sibling met.
     */
    std::vector<std::vector<int64_t>> observed;
};

/**
 * `TIMER_BETWEEN` as its siblings' occurrences arrive, in the order they happened (§5.5): with one
 * sibling, each gap between consecutive occurrences in a ball; with several, each time an
 * occurrence brings them all together in a ball, the shortest span ending at it that holds one of
 * each. A set forms once: an occurrence whose sibling already completed it starts the next set, so
 * in `a b b` the second `b` pairs nothing, while `a b a` pairs both `a`s. A sliding window kept
 * open, so each occurrence costs constant time on average. Every value is reported and stays
 * observed: `LE` finds the shortest span among them, `GE` the longest.
 */
class SpanWatch
{
public:
    explicit SpanWatch(size_t siblings)
        : m_siblings {siblings}
    {
    }

    /** Adds an occurrence of the sibling at @p sibling; the value it observes, if any. */
    std::optional<int64_t> add(const Occurrence &occurrence, size_t sibling)
    {
        auto &ball = m_balls[occurrence.span];
        if (m_siblings == 1) {
            const auto previous = std::exchange(ball.lastMs, occurrence.timeMs);
            if (!previous) {
                return std::nullopt;
            }
            return std::max<int64_t>(0, occurrence.timeMs - *previous);
        }

        if (ball.inWindow.empty()) {
            ball.inWindow.assign(m_siblings, 0);
        }
        ball.window.emplace_back(occurrence.timeMs, sibling);
        if (ball.inWindow[sibling]++ == 0) {
            ++ball.covered;
        }

        std::optional<int64_t> shortest;
        while (ball.covered == m_siblings) {
            const auto width =
                    std::max<int64_t>(0, ball.window.back().first - ball.window.front().first);
            shortest = shortest ? std::min(*shortest, width) : width;
            if (--ball.inWindow[ball.window.front().second] == 0) {
                --ball.covered;
            }
            ball.window.pop_front();
        }
        return shortest;
    }

private:
    struct Ball {
        std::optional<int64_t> lastMs;
        std::deque<std::pair<int64_t, size_t>> window;
        std::vector<size_t> inWindow;
        size_t covered {0};
    };

    size_t m_siblings;
    std::map<size_t, Ball> m_balls;
};

/**
 * `TIMER_BETWEEN` over its siblings' occurrences: in each ball, in the order they happened, the
 * values @ref SpanWatch observes. An observation once made stays made (§7.7): `LE` keeps the
 * shortest span, `GE` the longest.
 */
std::vector<int64_t> spansOf(const std::vector<std::vector<Occurrence>> &siblings)
{
    std::vector<std::pair<const Occurrence *, size_t>> events;
    for (size_t s = 0; s < siblings.size(); ++s) {
        for (const auto &o : siblings[s]) {
            events.emplace_back(&o, s);
        }
    }
    // Rows can share a millisecond: the row keeps them in the order they were committed
    std::ranges::stable_sort(events, [](const auto &a, const auto &b) {
        return std::tie(a.first->span, a.first->timeMs, a.first->row)
             < std::tie(b.first->span, b.first->timeMs, b.first->row);
    });

    SpanWatch watch {siblings.size()};
    std::vector<int64_t> rv;
    for (const auto &[occurrence, sibling] : events) {
        if (const auto span = watch.add(*occurrence, sibling)) {
            rv.push_back(*span);
        }
    }
    return rv;
}

/** `BALL` over its siblings' occurrences, those that qualified: the balls they happened on. */
template<typename Siblings>
std::vector<int64_t> ballsOf(const Siblings &siblings)
{
    std::vector<int64_t> rv;
    for (const auto &occurrencesOfSibling : siblings) {
        for (const auto &o : occurrencesOfSibling) {
            rv.push_back(o.ball);
        }
    }
    return rv;
}

/** What one occurrence adds to an instant-valued rule: an `EVENT` operation its amount, else 1. */
int64_t contribution(const Rule &rule, const Occurrence &occurrence)
{
    return rule.type == RuleType::Event ? occurrence.value : 1;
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
        for (size_t i = 0; i < definition.rules.size(); ++i) {
            const auto &rule = definition.rules[i];
            if (rule.type == RuleType::Ball) {
                m_ballRules.push_back(&rule);
            }
            if (isTimerWindow(definition, i)) {
                m_windows.push_back(&rule);
            }
        }
        if (!m_windows.empty()) {
            m_windowTally = tallyWindows();
        }
        if (const auto *rule = activationRule(definition)) {
            m_activation = tallyActivations(static_cast<size_t>(rule - definition.rules.data()));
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

        // A MODE_ACTIVATION rule and its siblings are judged by its tally (§5.5.3)
        if (m_activation) {
            if (index == m_activation->index) {
                // This session's activations that counted, on top of earlier sessions' (§7.7)
                return resolveAccumulator(addSaturating(carried, m_activation->qualified), rule);
            }
            return activationSibling(*m_activation, index, baseline);
        }

        // A timer window times its siblings' facts rather than a ball or the session, and they
        // count within one window at a time (§5.5)
        if (isWindow(rule)) {
            return timerWindow(index, baseline);
        }
        if (!m_windows.empty() && isInstantValued(rule.type)) {
            return resolveObservation(m_windowTally.observed[index], rule, baseline);
        }

        switch (rule.type) {
        case RuleType::Mode:
        case RuleType::ModeCompleted:
        case RuleType::ModeStack:
        case RuleType::Event:
            // The session's value first, then one clip against the stored lifetime value: a value
            // at an int64 bound must not make the result depend on the order of events
            return resolveAccumulator(addSaturating(carried, instantValue(rule)), rule);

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
            // A player who has not played has no session to time, and its 0 would meet an LE rule
            if (m_facts.turns().empty() && rule.comparison != Comparison::Ge && !baseline) {
                return std::nullopt;
            }
            // Still running until the session ends: a turn that closed may resume (§5.5)
            return resolveActivations({{m_facts.sessionTimeMs(), !m_session.facts.finished()}},
                                      rule, baseline);

        case RuleType::TimerBall:
            return timerBall(rule, baseline);

        case RuleType::TimerMode:
            return timerMode(rule, baseline);

        case RuleType::TimerBetween:
            return resolveObservation(spansOf(siblingOccurrences(index)), rule, baseline);

        case RuleType::Ball:
            return resolveObservation(ballsOf(siblingOccurrences(index)), rule, baseline);

        case RuleType::Calendar:
            // The sessions in which something qualified, counting this one once (§5.5.2)
            return resolveAccumulator(addSaturating(carried, sessionQualifies() ? 1 : 0), rule);

        case RuleType::ModeActivation:
            break; // Judged with its tally above; a second one is refused by the checks (§6.5)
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

    /** Whether @p rule is one of the achievement's timer windows. */
    bool isWindow(const Rule &rule) const
    {
        return std::ranges::find(m_windows, &rule) != m_windows.end();
    }

    /**
     * How long the ball at @p span, or the session for a `TIMER_SESSION` @p window, had lasted at
     * @p timeMs; nullopt for a span the player never played.
     */
    std::optional<int64_t> elapsed(const Rule &window, int64_t timeMs, size_t span) const
    {
        if (window.type == RuleType::TimerSession) {
            return m_facts.sessionTimeAt(timeMs);
        }
        return m_facts.ballTimeAt(span, timeMs);
    }

    /**
     * Whether something that happened at @p timeMs on ball span @p span is inside every timer
     * window: within its target of the ball's or the session's start (§5.5). With no timer window,
     * everything is.
     */
    bool inTimerWindows(int64_t timeMs, size_t span) const
    {
        return std::ranges::all_of(m_windows, [&](const Rule *window) {
            const auto e = elapsed(*window, timeMs, span);
            return e && satisfies(*e, window->comparison, window->target);
        });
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
            return !qualifies(o.ball) || !inWindows(o.timeMs, o.endMs)
                || !inTimerWindows(o.timeMs, o.span);
        });
        return all;
    }

    /** An instant-valued rule's value: its occurrences, or for `EVENT` the net sum of them. */
    int64_t instantValue(const Rule &rule) const
    {
        int64_t value = 0;
        for (const auto &o : occurrences(rule)) {
            value = addSaturating(value, contribution(rule, o));
        }
        return value;
    }

    /**
     * Sibling rules of a qualifier: every other instant-valued rule, which is all of them but a
     * `MODE_ACTIVATION`, by construction.
     */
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

    /** `MODE_SCORE`'s activations of any listed mode, inside the windows, in the order they began.
     */
    std::vector<ModeRun> qualifyingRuns(const Rule &rule) const
    {
        auto runs = acrossList(rule, [this](const std::string &mode) {
            return m_session.facts.modeRuns(mode, m_session.player);
        });
        std::ranges::stable_sort(runs, {}, &ModeRun::startMs);
        const auto running = m_session.facts.nowMs() + 1;
        std::erase_if(runs, [&](const ModeRun &run) {
            return !inWindows(run.startMs, run.endMs.value_or(running))
                || !inTimerWindows(run.startMs, run.span);
        });
        return runs;
    }

    /** `TIMER_MODE`'s activations of any listed mode, inside the windows, in the order they began.
     */
    std::vector<Duration> timedActivations(const Rule &rule) const
    {
        auto durations = acrossList(rule, [this](const std::string &mode) {
            return m_facts.activationDurations(mode);
        });
        std::ranges::stable_sort(durations, {}, &Duration::startMs);
        std::erase_if(durations, [this](const Duration &d) {
            return !inWindows(d.startMs, d.endMs) || !inTimerWindows(d.startMs, d.span);
        });
        return durations;
    }

    std::vector<int64_t> scoreValues() const
    {
        if (!m_windows.empty()) {
            std::vector<int64_t> rv;
            for (const auto &sample : windowScoreSamples()) {
                rv.push_back(sample.score);
            }
            // For an `unlimited` window, one value per session: the last taken inside the windows
            if (m_unlimited && rv.size() > 1) {
                rv.erase(rv.begin(), rv.end() - 1);
            }
            return rv;
        }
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

    /** `TIMER_BALL`: one duration per ball the player played, the one in play still running (§5.5).
     */
    std::optional<RuleProgress> timerBall(const Rule &rule, const RuleProgress *baseline) const
    {
        std::vector<ActivationValue> durations;
        for (const auto &d : m_facts.ballDurations()) {
            durations.push_back({d.ms, d.open});
        }
        // A player who has not played has no ball to time, and its 0 would meet an LE rule
        if (durations.empty() && rule.comparison != Comparison::Ge && !baseline) {
            return std::nullopt;
        }
        return resolveActivations(durations, rule, baseline);
    }

    /**
     * `SCORE` beside a timer window: each value the player's score took, on the row it took it, if
     * that row is inside every timer window and every `CALENDAR` window. A score carried into a
     * later ball is not taken again there, so a million reached late on one ball does not count
     * early on the next.
     */
    std::vector<ScoreSample> windowScoreSamples() const
    {
        std::vector<ScoreSample> rv;
        std::optional<int64_t> previous;
        for (const auto &sample : m_facts.ownRowScores()) {
            const bool taken = sample.score != previous;
            previous = sample.score;
            if (taken && inTimerWindows(sample.timeMs, sample.span)
                && inWindows(sample.timeMs, sample.timeMs + 1)) {
                rv.push_back(sample);
            }
        }
        return rv;
    }

    /**
     * A timer window (§5.5): how long its ball or session had lasted when each window first had
     * every sibling met (@ref tallyWindows). While none has it has no verdict, rather than the `0`
     * an `LE` would take, and a stored one stands as it is: its value is when everything came
     * together, not a measure of nothing having happened.
     */
    std::optional<RuleProgress> timerWindow(size_t index, const RuleProgress *baseline) const
    {
        const auto &values = m_windowTally.observed[index];
        if (values.empty()) {
            return baseline ? std::optional {*baseline} : std::nullopt;
        }
        return resolveObservation(values, m_definition.rules[index], baseline);
    }

    /**
     * The timer windows (§5.5), each judged on its own facts: with a `TIMER_BALL` window, one per
     * qualifying ball the player played; otherwise one for the player's session. Inside a window
     * the siblings are judged at each instant: its start, and each sibling fact as it happens,
     * counting what happened in that window up to then. Facts sharing a millisecond happen
     * together. The window is met at the first instant at which every sibling is, so "no multiball
     * in the first 30 s of a ball" is met as the ball starts, and "a multiball before any wizard"
     * by a multiball in a ball whose wizard comes later or never.
     *
     * An instant-valued sibling counts its occurrences in the window; one with none is `0`. An
     * observation sibling (`SCORE`, `MODE_SCORE`, `TIMER_MODE`) is met by any value observed in
     * the window so far, which a score carried into the ball is not; with none it is unmet.
     */
    WindowTally tallyWindows() const
    {
        const auto &rules = m_definition.rules;
        WindowTally tally {std::vector<std::vector<int64_t>>(rules.size())};

        struct Fact {
            int64_t timeMs {0};
            size_t span {0};
            size_t rule {0};
            int64_t value {0};
            bool open {false};
        };
        std::vector<Fact> facts;
        std::vector<size_t> siblings;
        for (size_t i = 0; i < rules.size(); ++i) {
            const auto &rule = rules[i];
            if (!isWindowSibling(rule.type)) {
                continue;
            }
            siblings.push_back(i);
            switch (rule.type) {
            case RuleType::ModeScore:
                for (const auto &run : qualifyingRuns(rule)) {
                    const bool ge = rule.comparison == Comparison::Ge;
                    facts.push_back(
                            {run.startMs, run.span, i, ge ? run.peakGain : run.gain, run.open()});
                }
                break;
            case RuleType::TimerMode:
                for (const auto &d : timedActivations(rule)) {
                    facts.push_back({d.startMs, d.span, i, d.ms, d.open});
                }
                break;
            case RuleType::Score:
                for (const auto &sample : windowScoreSamples()) {
                    facts.push_back({sample.timeMs, sample.span, i, sample.score, false});
                }
                break;
            default:
                for (const auto &o : occurrences(rule)) {
                    facts.push_back({o.timeMs, o.span, i, contribution(rule, o), false});
                }
                break;
            }
        }
        std::ranges::stable_sort(facts, {}, &Fact::timeMs);

        // Each window's start and facts; a TIMER_SESSION window's is the player's first ball's
        const bool byBall = std::ranges::any_of(
                m_windows, [](const Rule *w) { return w->type == RuleType::TimerBall; });
        std::map<size_t, std::pair<int64_t, std::vector<Fact>>> windows;
        for (const auto &ball : m_facts.ballDurations()) {
            if (!byBall) {
                windows[ball.span].first = ball.startMs;
                break;
            }
            if (qualifies(ball.ball)) {
                windows[ball.span].first = ball.startMs;
            }
        }
        for (const auto &fact : facts) {
            const auto it = byBall ? windows.find(fact.span) : windows.begin();
            if (it != windows.end()) {
                it->second.second.push_back(fact);
            }
        }

        for (const auto &[span, window] : windows) {
            const auto &[startMs, inside] = window;
            std::vector<int64_t> value(rules.size(), 0);
            std::vector<bool> observedMet(rules.size(), false);
            bool met = false;
            auto next = inside.begin();
            std::optional<int64_t> instant = startMs;
            while (instant) {
                const auto t = *instant;
                for (; next != inside.end() && next->timeMs <= t; ++next) {
                    const auto &rule = rules[next->rule];
                    if (isInstantValued(rule.type)) {
                        value[next->rule] = addSaturating(value[next->rule], next->value);
                    } else {
                        observedMet[next->rule] =
                                observedMet[next->rule] || meets(rule, next->value, next->open);
                    }
                }
                instant = next == inside.end() ? std::nullopt : std::optional {next->timeMs};
                if (!inTimerWindows(t, span)) {
                    continue;
                }

                bool all = true;
                for (const auto i : siblings) {
                    const auto &rule = rules[i];
                    if (isInstantValued(rule.type)) {
                        tally.observed[i].push_back(value[i]);
                        all = all && satisfies(value[i], rule.comparison, rule.target);
                    } else {
                        all = all && observedMet[i];
                    }
                }
                if (all && !met) {
                    met = true;
                    for (const Rule *w : m_windows) {
                        if (const auto e = elapsed(*w, t, span)) {
                            tally.observed[static_cast<size_t>(w - rules.data())].push_back(*e);
                        }
                    }
                }
            }
        }
        return tally;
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
     * `MODE_ACTIVATION` (§5.5.3): each activation of its mode that the player owns, with the
     * siblings counted on that activation's own rows only, from the row it arrived on to the row it
     * left on. An activation counts once its siblings are all met at some row inside it, closed or
     * not; facts only accrue, so it stays counted even if an `EVENT` falls back later.
     *
     * Each sibling's occurrences are read once, then walked row by row inside each activation with
     * running values, so the cost is linear in the session's facts. A qualifier's observations
     * accrue as they do anywhere (@ref SpanWatch).
     */
    ActivationTally tallyActivations(size_t index) const
    {
        const auto &rules = m_definition.rules;
        ActivationTally tally {index, 0, std::vector<int64_t>(rules.size(), 0),
                               std::vector<std::vector<int64_t>>(rules.size())};

        std::vector<size_t> instant;
        std::optional<size_t> qualifier;
        std::vector<std::vector<Occurrence>> facts(rules.size());
        for (size_t i = 0; i < rules.size(); ++i) {
            if (isInstantValued(rules[i].type)) {
                instant.push_back(i);
                facts[i] = occurrences(rules[i]);
                std::ranges::stable_sort(facts[i], {}, &Occurrence::row);
            } else if (isQualifier(rules[i].type)) {
                qualifier = i;
            }
        }
        const bool between = qualifier && rules[*qualifier].type == RuleType::TimerBetween;

        for (const auto &run : m_session.facts.modeRuns(rules[index].reference, m_session.player)) {
            // Each sibling's occurrences on the activation's rows, both ends included
            std::vector<std::span<const Occurrence>> inside(rules.size());
            std::vector<size_t> rows;
            for (const auto i : instant) {
                const auto first =
                        std::ranges::lower_bound(facts[i], run.firstRow, {}, &Occurrence::row);
                const auto end = run.lastRow ? std::ranges::upper_bound(facts[i], *run.lastRow, {},
                                                                        &Occurrence::row)
                                             : facts[i].end();
                inside[i] = {first, end};
                for (const auto &o : inside[i]) {
                    rows.push_back(o.row);
                }
            }
            std::ranges::sort(rows);
            rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

            // A BALL qualifier is met by any occurrence, as occurrences() kept only those on its
            // balls; a TIMER_BETWEEN one once a span it observed meets it
            SpanWatch spans {instant.size()};
            bool qualified = !between;

            std::vector<size_t> seen(rules.size(), 0);
            std::vector<int64_t> value(rules.size(), 0);
            bool counted = false;
            for (const auto row : rows) {
                bool met = true;
                for (size_t k = 0; k < instant.size(); ++k) {
                    const auto i = instant[k];
                    for (; seen[i] < inside[i].size() && inside[i][seen[i]].row <= row; ++seen[i]) {
                        const auto &o = inside[i][seen[i]];
                        value[i] = addSaturating(value[i], contribution(rules[i], o));
                        if (!between) {
                            continue;
                        }
                        if (const auto span = spans.add(o, k)) {
                            const auto &rule = rules[*qualifier];
                            tally.observed[*qualifier].push_back(*span);
                            qualified = qualified || satisfies(*span, rule.comparison, rule.target);
                        }
                    }
                    tally.best[i] = std::max(tally.best[i], value[i]);
                    met = met && satisfies(value[i], rules[i].comparison, rules[i].target);
                }
                counted = counted || (met && qualified);
            }
            tally.qualified += counted ? 1 : 0;

            if (qualifier && !between) {
                auto &observed = tally.observed[*qualifier];
                const auto balls = ballsOf(inside);
                observed.insert(observed.end(), balls.begin(), balls.end());
            }
        }
        return tally;
    }

    /**
     * A sibling of the `MODE_ACTIVATION` rule (§5.5.3, §7.7): an instant-valued one reports its
     * best single activation, which a baseline can only raise, never add to; a `BALL` or
     * `TIMER_BETWEEN` one what it observed inside activations, merged by predicate.
     */
    RuleProgress activationSibling(const ActivationTally &tally, size_t index,
                                   const RuleProgress *baseline) const
    {
        const auto &rule = m_definition.rules[index];
        if (isQualifier(rule.type)) {
            return resolveObservation(tally.observed[index], rule, baseline);
        }
        const int64_t best = tally.best[index];
        return resolveAccumulator(baseline ? std::max(baseline->value, best) : best, rule);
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
            return !scoreValues().empty();
        default:
            return !occurrences(rule).empty();
        }
    }

    const Definition &m_definition;
    const EvaluationContext &m_context;
    const PlayerSession &m_session;
    const PlayerFacts &m_facts;
    const bool m_unlimited;
    const CalendarMatcher m_calendar;
    std::vector<const Rule *> m_ballRules;
    std::vector<const Rule *> m_windows;
    std::optional<ActivationTally> m_activation;
    WindowTally m_windowTally;
};

} // namespace

Evaluation evaluate(const Definition &definition, const EvaluationContext &context)
{
    return AchievementEvaluator {definition, context}.evaluate();
}

} // namespace achievements
} // namespace detail
} // namespace scorbit
