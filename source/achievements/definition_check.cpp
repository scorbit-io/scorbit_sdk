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

#include "definition_check.h"
#include "timeline_row.h"
#include "../event_ops.h"
#include <fmt/format.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace scorbit {
namespace detail {
namespace achievements {

namespace {

/** A `CALENDAR` rule (§5.5.2, §6.4, §6.5). */
std::optional<std::string> findCalendarProblem(const Definition &definition, size_t index,
                                               const CalendarData &calendar)
{
    const auto &rule = definition.rules[index];
    if (!rule.calendar) {
        return fmt::format("rule {} (CALENDAR) has an unparseable condition '{}'", index,
                           rule.reference);
    }
    if (rule.comparison != Comparison::Ge || rule.target < 1) {
        return fmt::format("rule {} (CALENDAR) must be GE 1 or more, got {} {}", index,
                           toString(rule.comparison), rule.target);
    }
    if (rule.calendar->isLocalTime() && !calendar.offsets) {
        return fmt::format("rule {} (CALENDAR) needs the venue's UTC offsets, which were not "
                           "delivered",
                           index);
    }

    bool hasLastingSibling = false;
    for (size_t i = 0; i < definition.rules.size(); ++i) {
        const auto &sibling = definition.rules[i];
        if (i == index) {
            continue;
        }
        if (!isCalendarSibling(sibling.type)) {
            return fmt::format("rule {} (CALENDAR) can't restrict rule {} ({})", index, i,
                               toString(sibling.type));
        }
        if (sibling.calendar && sibling.calendar->anchor != rule.calendar->anchor) {
            return fmt::format("rules {} and {} (CALENDAR) use different anchors", index, i);
        }
        hasLastingSibling = hasLastingSibling || sibling.type == RuleType::Mode
                         || sibling.type == RuleType::ModeStack
                         || sibling.type == RuleType::ModeScore
                         || sibling.type == RuleType::TimerMode;
    }

    // Only something that lasts can be active inside a window
    if (rule.calendar->anchor == CalendarAnchor::Active && !hasLastingSibling) {
        return fmt::format("rule {} (CALENDAR) is anchored 'active:' without a MODE, MODE_STACK, "
                           "MODE_SCORE or TIMER_MODE sibling",
                           index);
    }
    return std::nullopt;
}

/**
 * A reference that may be an any-of list (§5.3, §6.4): each entry valid alone, no two the same
 * mode by body or the same key. A single name is a list of one.
 */
std::optional<std::string> findListProblem(const Definition &definition, size_t index)
{
    const auto &rule = definition.rules[index];
    const bool modes = acceptsModeList(rule.type);

    if (rule.anyOf.empty()) {
        return fmt::format("rule {} ({}) names nothing", index, toString(rule.type));
    }

    for (size_t e = 0; e < rule.anyOf.size(); ++e) {
        const auto &entry = rule.anyOf[e];
        if (modes ? !isValidRuleName(entry) : entry.empty()) {
            return fmt::format("rule {} ({}) has invalid reference '{}'", index,
                               toString(rule.type), entry);
        }
        const auto same = [&](const std::string &other) {
            return modes ? modeBody(other) == modeBody(entry) : other == entry;
        };
        if (std::any_of(rule.anyOf.begin(), rule.anyOf.begin() + e, same)) {
            return fmt::format("rule {} ({}) lists '{}' twice", index, toString(rule.type), entry);
        }
    }

    // A lifetime count stored by an SDK that reads the list as one unmatched name never grows, so
    // an upper bound on it could hold on a stale count (§6.4)
    if (rule.anyOf.size() > 1 && definition.evaluation == EvaluationClass::Unlimited
        && (rule.type == RuleType::Mode || rule.type == RuleType::ModeCompleted)
        && rule.comparison != Comparison::Ge) {
        return fmt::format("rule {} ({}) on a list must be GE in an unlimited achievement, got {}",
                           index, toString(rule.type), toString(rule.comparison));
    }
    return std::nullopt;
}

/** The siblings of a rule, by what may stand beside a qualifier or a `MODE_ACTIVATION` (§6.5). */
struct Siblings {
    size_t instant {0};
    size_t qualifiers {0};
    size_t activations {0};

    /** The first sibling that is not instant-valued, a `MODE_ACTIVATION` aside. */
    std::optional<size_t> firstNotInstant;

    /** The first sibling that is none of the three. */
    std::optional<size_t> firstOther;
};

Siblings siblingsOf(const Definition &definition, size_t index)
{
    Siblings rv;
    for (size_t i = 0; i < definition.rules.size(); ++i) {
        const auto type = definition.rules[i].type;
        if (i == index) {
            continue;
        }
        if (isInstantValued(type)) {
            ++rv.instant;
            continue;
        }
        if (type == RuleType::ModeActivation) {
            ++rv.activations;
            continue;
        }
        if (!rv.firstNotInstant) {
            rv.firstNotInstant = i;
        }
        if (isQualifier(type)) {
            ++rv.qualifiers;
        } else if (!rv.firstOther) {
            rv.firstOther = i;
        }
    }
    return rv;
}

/**
 * A `MODE_ACTIVATION` rule (§5.5.3, §6.4, §6.5, §6.6): its count is judged against its siblings,
 * which must be met at an instant inside one activation, so each instant-valued sibling is GE 1 or
 * more, and at most one `BALL` or `TIMER_BETWEEN` may qualify them further.
 */
std::optional<std::string> findActivationProblem(const Definition &definition, size_t index)
{
    const auto &rule = definition.rules[index];
    if (!isValidRuleName(rule.reference)) {
        return fmt::format("rule {} (MODE_ACTIVATION) has invalid reference '{}'", index,
                           rule.reference);
    }
    if (rule.comparison != Comparison::Ge || rule.target < 1) {
        return fmt::format("rule {} (MODE_ACTIVATION) must be GE 1 or more, got {} {}", index,
                           toString(rule.comparison), rule.target);
    }
    if (definition.isTrophy) {
        return fmt::format("rule {} (MODE_ACTIVATION) can't be carried by a trophy", index);
    }

    for (size_t i = 0; i < definition.rules.size(); ++i) {
        const auto &sibling = definition.rules[i];
        if (i != index && isInstantValued(sibling.type)
            && (sibling.comparison != Comparison::Ge || sibling.target < 1)) {
            return fmt::format(
                    "rule {} ({}) beside MODE_ACTIVATION must be GE 1 or more, got {} {}", i,
                    toString(sibling.type), toString(sibling.comparison), sibling.target);
        }
    }

    const auto siblings = siblingsOf(definition, index);
    if (siblings.firstOther) {
        const auto i = *siblings.firstOther;
        return fmt::format("rule {} (MODE_ACTIVATION) can't count rule {} ({})", index, i,
                           toString(definition.rules[i].type));
    }
    if (siblings.activations > 0) {
        return fmt::format("rule {} (MODE_ACTIVATION) is one of {}, at most one is allowed", index,
                           siblings.activations + 1);
    }
    if (siblings.instant == 0) {
        return fmt::format("rule {} (MODE_ACTIVATION) needs an instant-valued sibling", index);
    }
    if (siblings.qualifiers > 1) {
        return fmt::format("rule {} (MODE_ACTIVATION) takes one BALL or one TIMER_BETWEEN, not {}",
                           index, siblings.qualifiers);
    }
    return std::nullopt;
}

std::optional<std::string> findRuleProblem(const Definition &definition, size_t index,
                                           const CalendarData &calendar)
{
    const auto &rule = definition.rules[index];

    if (acceptsList(rule.type)) {
        if (auto problem = findListProblem(definition, index)) {
            return problem;
        }
    }

    if (rule.type == RuleType::Event && !isValidRuleName(rule.reference)) {
        return fmt::format("rule {} (EVENT) has invalid reference '{}'", index, rule.reference);
    }

    if (rule.type == RuleType::ModeActivation) {
        if (auto problem = findActivationProblem(definition, index)) {
            return problem;
        }
    }

    if (rule.type == RuleType::ModeStack) {
        if (rule.stackModes.size() < 2) {
            return fmt::format("rule {} (MODE_STACK) must name two or more modes, got '{}'", index,
                               rule.reference);
        }
        for (const auto &mode : rule.stackModes) {
            if (!isValidRuleName(mode)) {
                return fmt::format("rule {} (MODE_STACK) has invalid mode name '{}'", index, mode);
            }
        }
    }

    // The API names which score in the reference; blank and "score" are the total score, the
    // only one the timeline carries (e.g. "ball_score" is not evaluable here)
    if (rule.type == RuleType::Score && !rule.reference.empty() && rule.reference != "score") {
        return fmt::format("rule {} (SCORE) has unsupported reference '{}'", index, rule.reference);
    }

    // A prerequisite rule asks that the prerequisite is held, nothing else (§6.4)
    if (rule.type == RuleType::Achievement
        && ((rule.comparison != Comparison::Ge && rule.comparison != Comparison::Eq)
            || rule.target != 1)) {
        return fmt::format("rule {} (ACHIEVEMENT) must be GE 1 or EQ 1, got {} {}", index,
                           toString(rule.comparison), rule.target);
    }

    if (rule.type == RuleType::Calendar) {
        if (auto problem = findCalendarProblem(definition, index, calendar)) {
            return problem;
        }
    }

    // A MODE_ACTIVATION beside a qualifier supplies no fact to qualify, so it is not counted as a
    // sibling, and at most one is allowed (§5.5, §6.5)
    if (isQualifier(rule.type)) {
        const auto siblings = siblingsOf(definition, index);
        if (siblings.firstNotInstant) {
            const auto i = *siblings.firstNotInstant;
            return fmt::format(
                    "rule {} ({}) has a sibling that is not instant-valued: rule {} ({})", index,
                    toString(rule.type), i, toString(definition.rules[i].type));
        }
        if (siblings.activations > 1) {
            return fmt::format(
                    "rule {} ({}) has {} MODE_ACTIVATION siblings, at most one is allowed", index,
                    toString(rule.type), siblings.activations);
        }
        if (siblings.instant == 0) {
            return fmt::format("rule {} ({}) needs at least one sibling rule", index,
                               toString(rule.type));
        }
    }

    return std::nullopt;
}

} // namespace

std::optional<std::string> findEvaluationProblem(const Definition &definition,
                                                 const CalendarData &calendar)
{
    if (definition.key.empty()) {
        return "achievement has no key";
    }

    if (definition.rules.empty()) {
        return "achievement has no rules";
    }

    for (size_t i = 0; i < definition.rules.size(); ++i) {
        if (auto problem = findRuleProblem(definition, i, calendar)) {
            return problem;
        }
    }

    return std::nullopt;
}

std::vector<std::string> removeCyclicChains(std::vector<Definition> &definitions)
{
    std::unordered_map<std::string, const Definition *> byKey;
    for (const auto &definition : definitions) {
        byKey.emplace(definition.key, &definition);
    }

    // Depth-first search; a key is "bad" when it is on, or reaches, a cycle.
    enum class Mark { Visiting, Good, Bad };
    std::unordered_map<std::string, Mark> marks;

    auto visit = [&](auto &&self, const std::string &key) -> bool {
        if (const auto it = marks.find(key); it != marks.end()) {
            return it->second != Mark::Good; // Visiting means we closed a cycle
        }

        const auto defIt = byKey.find(key);
        if (defIt == byKey.end()) {
            return false; // Not delivered: not part of any local cycle
        }

        marks[key] = Mark::Visiting;
        bool bad = false;
        for (const auto &rule : defIt->second->rules) {
            if (rule.type != RuleType::Achievement) {
                continue;
            }
            // Every listed key: a cycle through any alternative is still a cycle (§6.6)
            for (const auto &prerequisite : rule.anyOf) {
                if (self(self, prerequisite)) {
                    bad = true;
                }
            }
        }
        marks[key] = bad ? Mark::Bad : Mark::Good;
        return bad;
    };

    std::vector<std::string> removed;
    for (const auto &definition : definitions) {
        if (visit(visit, definition.key)) {
            removed.push_back(definition.key);
        }
    }

    const std::unordered_set<std::string> removedSet(removed.begin(), removed.end());
    std::erase_if(definitions,
                  [&](const Definition &definition) { return removedSet.count(definition.key); });

    return removed;
}

} // namespace achievements
} // namespace detail
} // namespace scorbit
