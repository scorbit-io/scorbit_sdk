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

#include "definition.h"
#include "timeline_row.h"
#include <algorithm>
#include <array>
#include <utility>

namespace scorbit {
namespace detail {
namespace achievements {

namespace {

constexpr auto RULE_TYPE_NAMES = std::to_array<std::pair<RuleType, std::string_view>>({
        {RuleType::Mode, "MODE"},
        {RuleType::ModeCompleted, "MODE_COMPLETED"},
        {RuleType::ModeStack, "MODE_STACK"},
        {RuleType::Score, "SCORE"},
        {RuleType::Event, "EVENT"},
        {RuleType::Session, "SESSION"},
        {RuleType::TimerSession, "TIMER_SESSION"},
        {RuleType::TimerBall, "TIMER_BALL"},
        {RuleType::TimerMode, "TIMER_MODE"},
        {RuleType::TimerBetween, "TIMER_BETWEEN"},
        {RuleType::Ball, "BALL"},
        {RuleType::Achievement, "ACHIEVEMENT"},
        {RuleType::ModeScore, "MODE_SCORE"},
        {RuleType::Calendar, "CALENDAR"},
        {RuleType::ModeActivation, "MODE_ACTIVATION"},
});

constexpr auto COMPARISON_NAMES = std::to_array<std::pair<Comparison, std::string_view>>({
        {Comparison::Eq, "="},
        {Comparison::Le, "<="},
        {Comparison::Ge, ">="},
        {Comparison::Ne, "!="},
});

template<typename Enum, size_t N>
std::optional<Enum> lookup(const std::array<std::pair<Enum, std::string_view>, N> &table,
                           std::string_view str)
{
    for (const auto &[value, name] : table) {
        if (name == str) {
            return value;
        }
    }
    return std::nullopt;
}

template<typename Enum, size_t N>
std::string_view lookup(const std::array<std::pair<Enum, std::string_view>, N> &table, Enum value)
{
    for (const auto &[v, name] : table) {
        if (v == value) {
            return name;
        }
    }
    return {};
}

std::string trimmed(std::string_view str)
{
    constexpr std::string_view whitespace {" \t\r\n\f\v"};
    const auto first = str.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = str.find_last_not_of(whitespace);
    return std::string {str.substr(first, last - first + 1)};
}

/**
 * Splits a MODE_STACK reference on commas. Each name is trimmed, as the API does when it validates
 * the list, and a name whose body (see @ref modeBody) is already listed is dropped: `NA:X` and
 * `MB:X` are one mode, so a stack can't be formed by a single mode. Names keep their spelling.
 */
std::vector<std::string> splitStack(const std::string &reference)
{
    std::vector<std::string> modes;
    size_t start = 0;
    while (start <= reference.size()) {
        const auto comma = reference.find(',', start);
        const auto end = comma == std::string::npos ? reference.size() : comma;
        auto mode = trimmed(std::string_view {reference}.substr(start, end - start));
        if (std::ranges::none_of(modes, [body = modeBody(mode)](const std::string &listed) {
                return modeBody(listed) == body;
            })) {
            modes.push_back(std::move(mode));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return modes;
}

/**
 * Splits an any-of reference on `|`. Entries are kept as written, neither trimmed nor
 * de-duplicated, since they are compared byte for byte (§4.3); an empty one is kept for the
 * checks to refuse.
 */
std::vector<std::string> splitAnyOf(std::string_view reference)
{
    std::vector<std::string> entries;
    size_t start = 0;
    for (;;) {
        const auto bar = reference.find('|', start);
        entries.emplace_back(reference.substr(start, bar - start));
        if (bar == std::string_view::npos) {
            return entries;
        }
        start = bar + 1;
    }
}

} // namespace

DefinitionSet::DefinitionSet(std::vector<Definition> definitions)
    : m_definitions {std::move(definitions)}
{
    m_index.reserve(m_definitions.size());
    for (size_t i = 0; i < m_definitions.size(); ++i) {
        m_index.emplace(m_definitions[i].key, i);
    }
}

const Definition *DefinitionSet::find(std::string_view key) const
{
    const auto it = m_index.find(std::string {key});
    return it == m_index.end() ? nullptr : &m_definitions[it->second];
}

bool satisfies(int64_t value, Comparison comparison, int64_t target)
{
    switch (comparison) {
    case Comparison::Eq:
        return value == target;
    case Comparison::Le:
        return value <= target;
    case Comparison::Ge:
        return value >= target;
    case Comparison::Ne:
        return value != target;
    }
    return false;
}

bool isObservation(RuleType type)
{
    switch (type) {
    case RuleType::Score:
    case RuleType::ModeScore:
    case RuleType::TimerSession:
    case RuleType::TimerBall:
    case RuleType::TimerMode:
    case RuleType::TimerBetween:
    case RuleType::Ball:
        return true;
    default:
        return false;
    }
}

bool isQualifier(RuleType type)
{
    return type == RuleType::TimerBetween || type == RuleType::Ball;
}

bool isInstantValued(RuleType type)
{
    switch (type) {
    case RuleType::Mode:
    case RuleType::ModeCompleted:
    case RuleType::ModeStack:
    case RuleType::Event:
        return true;
    default:
        return false;
    }
}

bool isRankingRule(RuleType type)
{
    switch (type) {
    case RuleType::Score:
    case RuleType::ModeScore:
    case RuleType::TimerSession:
    case RuleType::TimerBall:
    case RuleType::TimerMode:
    case RuleType::TimerBetween:
        return true;
    default:
        return false;
    }
}

bool isCalendarSibling(RuleType type)
{
    switch (type) {
    case RuleType::ModeScore:
    case RuleType::TimerMode:
    case RuleType::Score:
    case RuleType::Calendar:
        return true;
    default:
        return isInstantValued(type);
    }
}

bool isWindowSibling(RuleType type)
{
    return type != RuleType::Calendar && isCalendarSibling(type);
}

bool isTimerWindow(const Definition &definition, size_t index)
{
    const auto &rule = definition.rules[index];
    if ((rule.type != RuleType::TimerBall && rule.type != RuleType::TimerSession)
        || rule.comparison != Comparison::Le) {
        return false;
    }
    for (size_t i = 0; i < definition.rules.size(); ++i) {
        if (i != index && isWindowSibling(definition.rules[i].type)) {
            return true;
        }
    }
    return false;
}

bool acceptsModeList(RuleType type)
{
    return type == RuleType::Mode || type == RuleType::ModeCompleted || type == RuleType::TimerMode
        || type == RuleType::ModeScore;
}

bool acceptsList(RuleType type)
{
    return acceptsModeList(type) || type == RuleType::Achievement;
}

Rule makeRule(RuleType type, Comparison comparison, int64_t target, std::string reference)
{
    Rule rule;
    rule.type = type;
    rule.comparison = comparison;
    rule.target = target;
    rule.reference = std::move(reference);
    if (acceptsList(type)) {
        rule.anyOf = splitAnyOf(rule.reference);
    }
    if (type == RuleType::ModeStack) {
        rule.stackModes = splitStack(rule.reference);
    }
    if (type == RuleType::Calendar) {
        rule.calendar = parseCalendarCondition(rule.reference);
    }
    return rule;
}

BaselineMerge baselineMergeOf(const Definition &definition, size_t index)
{
    const auto type = definition.rules[index].type;
    if (type == RuleType::Achievement) {
        return BaselineMerge::Holding;
    }
    if (isObservation(type)) {
        return BaselineMerge::ByPredicate;
    }
    // Beside MODE_ACTIVATION, an instant-valued rule reports its best single activation, which a
    // sum would pool across activations (§5.5.3)
    if (isInstantValued(type) && activationRule(definition)) {
        return BaselineMerge::KeepHigher;
    }
    return BaselineMerge::Add;
}

const Rule *activationRule(const Definition &definition)
{
    const auto it = std::ranges::find(definition.rules, RuleType::ModeActivation, &Rule::type);
    return it == definition.rules.end() ? nullptr : &*it;
}

std::optional<RuleType> ruleTypeFromString(std::string_view str)
{
    return lookup(RULE_TYPE_NAMES, str);
}

std::string_view toString(RuleType type)
{
    return lookup(RULE_TYPE_NAMES, type);
}

std::optional<Comparison> comparisonFromString(std::string_view str)
{
    return lookup(COMPARISON_NAMES, str);
}

std::string_view toString(Comparison comparison)
{
    return lookup(COMPARISON_NAMES, comparison);
}

std::optional<Scope> scopeFromString(std::string_view str)
{
    if (str == "game") {
        return Scope::Game;
    }
    if (str == "venue") {
        return Scope::Venue;
    }
    if (str == "event") {
        return Scope::Event;
    }
    if (str == "global") {
        return Scope::Global;
    }
    return std::nullopt;
}

} // namespace achievements
} // namespace detail
} // namespace scorbit
