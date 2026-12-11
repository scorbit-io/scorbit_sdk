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

#include "achievement_test_support.h"
#include <../source/achievements/rule_evaluator.h>
#include <catch2/catch_test_macros.hpp>

// clazy:excludeall=non-pod-global-static

// MODE_ACTIVATION (§5.5.3): siblings counted inside one activation of a mode

using namespace achievement_test;

namespace {

constexpr auto GE = Comparison::Ge;
constexpr auto LE = Comparison::Le;
constexpr auto EQ = Comparison::Eq;

const std::string FAST_SCORING = "NA:Zuse Fast Scoring";
const std::string EXTENDED = "NA:Zuse Time Extended";

/** Evaluates achievements for player 1 of a timeline. */
struct Evaluator {
    Timeline timeline;
    Baselines baselines;

    Evaluation operator()(const Definition &def) const
    {
        static const HeldSet held;
        static const DefinitionSet definitions;
        const auto it = baselines.find(def.key);
        const EvaluationContext context {{timeline.facts, 1},
                                         it == baselines.end() ? nullptr : &it->second,
                                         held,
                                         definitions};
        return evaluate(def, context);
    }
};

/** Zuse Overtime (§5.6): extend Zuse twice in one Fast Scoring. */
Definition zuseOvertime(EvaluationClass evaluation = EvaluationClass::InSession)
{
    return definition("game-tron-zuse-overtime", evaluation,
                      {rule(RuleType::Mode, GE, 2, EXTENDED),
                       rule(RuleType::ModeActivation, GE, 1, FAST_SCORING)});
}

/** One extension: the extension mode shows beside Fast Scoring for a row, then goes. */
void extend(Timeline &timeline, int64_t atMs)
{
    timeline.at(atMs).modes({FAST_SCORING, EXTENDED}).commit();
    timeline.at(atMs + 100).modes({FAST_SCORING}).commit();
}

} // namespace

TEST_CASE("Zuse Overtime: extensions count inside one activation of the mode", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({FAST_SCORING}).commit();

    SECTION("Two in one Fast Scoring unlock it, before it ends")
    {
        extend(ev.timeline, 2000);
        CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {0, false});

        extend(ev.timeline, 3000);
        const auto result = ev(zuseOvertime());
        CHECK(result.rules.at(0) == RuleProgress {2, true});
        CHECK(result.rules.at(1) == RuleProgress {1, true});
        CHECK(result.allSatisfied);
    }

    SECTION("One in each of two Fast Scorings does not: activations never pool")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(3000).modes({}).commit();
        ev.timeline.at(4000).modes({FAST_SCORING}).commit();
        extend(ev.timeline, 5000);

        const auto result = ev(zuseOvertime());
        CHECK(result.rules.at(0) == RuleProgress {1, false}); // the best single activation
        CHECK(result.rules.at(1) == RuleProgress {0, false});
        CHECK_FALSE(result.allSatisfied);
    }

    SECTION("An extension on the row the mode leaves on is inside it")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(3000).modes({EXTENDED}).commit();
        CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {1, true});
    }

    SECTION("An extension on the row after it left is not")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(3000).modes({}).commit();
        ev.timeline.at(3000).modes({EXTENDED}).commit(); // same millisecond, next row
        CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {0, false});
    }

    SECTION("A completion or restart while it stays in game_modes is the same activation")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(2500).completed({FAST_SCORING}).commit();
        extend(ev.timeline, 3000);
        CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {1, true});
    }

    SECTION("It spans balls")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(3000).ball(2).commit();
        extend(ev.timeline, 4000);
        CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {1, true});
    }

    SECTION("Only the owner's facts count")
    {
        extend(ev.timeline, 2000);
        ev.timeline.at(3000).player(2).commit(); // Fast Scoring stays, now beside player 2
        extend(ev.timeline, 4000);

        const auto result = ev(zuseOvertime());
        CHECK(result.rules.at(0) == RuleProgress {1, false});
        CHECK(result.rules.at(1) == RuleProgress {0, false});
    }
}

TEST_CASE("MODE_ACTIVATION GE 2 needs two different activations", "[achievements]")
{
    const auto def = inSession("game-twice", {rule(RuleType::Mode, GE, 2, EXTENDED),
                                              rule(RuleType::ModeActivation, GE, 2, FAST_SCORING)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({FAST_SCORING}).commit();
    extend(ev.timeline, 2000);
    extend(ev.timeline, 3000);
    extend(ev.timeline, 4000);
    extend(ev.timeline, 5000);
    CHECK(ev(def).rules.at(1) == RuleProgress {1, false}); // four in one is still one

    ev.timeline.at(6000).modes({}).commit();
    ev.timeline.at(7000).modes({FAST_SCORING}).commit();
    extend(ev.timeline, 8000);
    extend(ev.timeline, 9000);
    const auto result = ev(def);
    CHECK(result.rules.at(0) == RuleProgress {4, true});
    CHECK(result.rules.at(1) == RuleProgress {2, true});
}

TEST_CASE("An unlimited MODE_ACTIVATION adds its baseline; its siblings keep the higher (7.7)",
          "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({FAST_SCORING}).commit();
    extend(ev.timeline, 2000);
    extend(ev.timeline, 3000);

    SECTION("Below the stored best, the sibling keeps it")
    {
        ev.baselines["game-tron-zuse-overtime"] =
                Baseline {true, {{0, RuleProgress {3, true}}, {1, RuleProgress {4, true}}}};
        const auto result = ev(zuseOvertime(EvaluationClass::Unlimited));
        CHECK(result.rules.at(0) == RuleProgress {3, true}); // not 3 + 2
        CHECK(result.rules.at(1) == RuleProgress {5, true}); // 4 + 1
    }

    SECTION("Above it, the session's best replaces it")
    {
        ev.baselines["game-tron-zuse-overtime"] =
                Baseline {false, {{0, RuleProgress {1, false}}, {1, RuleProgress {0, false}}}};
        const auto result = ev(zuseOvertime(EvaluationClass::Unlimited));
        CHECK(result.rules.at(0) == RuleProgress {2, true});
        CHECK(result.rules.at(1) == RuleProgress {1, true});
    }
}

TEST_CASE("An activation counts at the first commit its siblings are met, and stays counted",
          "[achievements]")
{
    const auto def = inSession("game-quorra-spins",
                               {rule(RuleType::Event, GE, 3, "spins"),
                                rule(RuleType::ModeActivation, GE, 1, "MB:Quorra Multiball")});
    Evaluator ev;
    ev.timeline.at(0).event("spins", 5).commit(); // before the multiball: not inside it
    ev.timeline.at(1000).modes({"MB:Quorra Multiball"}).commit();
    ev.timeline.at(2000).event("spins", 3).commit();
    ev.timeline.at(3000).event("spins", -2).commit();

    const auto result = ev(def);
    CHECK(result.rules.at(0) == RuleProgress {3, true}); // the most it reached in the activation
    CHECK(result.rules.at(1) == RuleProgress {1, true});
}

TEST_CASE("Quick Draw: hit the target within thirty seconds of starting the mode", "[achievements]")
{
    const auto quickDraw =
            inSession("game-quick-draw", {rule(RuleType::Mode, GE, 1, "NA:Target"),
                                          rule(RuleType::Mode, GE, 1, "NA:Mode X"),
                                          rule(RuleType::TimerBetween, LE, 30000),
                                          rule(RuleType::ModeActivation, GE, 1, "NA:Mode X")});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("10 s after the start")
    {
        ev.timeline.at(1000).modes({"NA:Mode X"}).commit();
        ev.timeline.at(11000).modes({"NA:Mode X", "NA:Target"}).commit();

        const auto result = ev(quickDraw);
        CHECK(result.rules.at(2) == RuleProgress {10000, true});
        CHECK(result.rules.at(3) == RuleProgress {1, true});
        CHECK(result.allSatisfied);
    }

    SECTION("10 s before the start: only facts inside the activation count")
    {
        ev.timeline.at(1000).modes({"NA:Target"}).commit();
        ev.timeline.at(2000).modes({}).commit();
        ev.timeline.at(11000).modes({"NA:Mode X"}).commit();

        const auto result = ev(quickDraw);
        CHECK(result.rules.at(0) == RuleProgress {0, false});
        CHECK(result.rules.at(2) == RuleProgress {0, false});
        CHECK(result.rules.at(3) == RuleProgress {0, false});

        // Without MODE_ACTIVATION, the target before the start would pass
        auto unordered = quickDraw;
        unordered.rules.pop_back();
        CHECK(ev(unordered).rules.at(2) == RuleProgress {10000, true});
    }

    SECTION("40 s after the start")
    {
        ev.timeline.at(1000).modes({"NA:Mode X"}).commit();
        ev.timeline.at(41000).modes({"NA:Mode X", "NA:Target"}).commit();

        const auto result = ev(quickDraw);
        CHECK(result.rules.at(2) == RuleProgress {40000, false});
        CHECK(result.rules.at(3) == RuleProgress {0, false});
    }

    SECTION("On the next ball, while the mode is still active: a span stays inside one ball")
    {
        ev.timeline.at(1000).modes({"NA:Mode X"}).commit();
        ev.timeline.at(5000).ball(2).commit();
        ev.timeline.at(6000).modes({"NA:Mode X", "NA:Target"}).commit();

        const auto result = ev(quickDraw);
        CHECK(result.rules.at(2) == RuleProgress {0, false});
        CHECK(result.rules.at(3) == RuleProgress {0, false});
    }
}

TEST_CASE("A BALL sibling observes only the occurrences inside an activation", "[achievements]")
{
    const auto def = inSession("game-ball-two", {rule(RuleType::Mode, GE, 1, "NA:Target"),
                                                 rule(RuleType::Ball, EQ, 2),
                                                 rule(RuleType::ModeActivation, GE, 1, "NA:X")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).ball(2).modes({"NA:Target"}).commit(); // ball 2, but no X yet
    ev.timeline.at(2000).modes({}).commit();
    ev.timeline.at(3000).modes({"NA:X"}).commit();
    CHECK(ev(def).rules.at(1) == RuleProgress {0, false});
    CHECK(ev(def).rules.at(2) == RuleProgress {0, false});

    ev.timeline.at(4000).modes({"NA:X", "NA:Target"}).commit();
    const auto result = ev(def);
    CHECK(result.rules.at(1) == RuleProgress {2, true});
    CHECK(result.rules.at(2) == RuleProgress {1, true});
}

TEST_CASE("The session's end closes an activation with its last row inside", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({FAST_SCORING}).commit();
    extend(ev.timeline, 2000);
    ev.timeline.at(3000).modes({FAST_SCORING, EXTENDED}).commit();
    ev.timeline.facts.finish(4000);

    CHECK(ev(zuseOvertime()).rules.at(1) == RuleProgress {1, true});
}

TEST_CASE("A qualifier keeps what met it, so it agrees with the activation it counted",
          "[achievements]")
{
    // Two siblings at least 2 s apart: met at 2.5 s, then a later `a` shortens the span to 0.1 s
    const auto def = inSession("game-apart", {rule(RuleType::Event, GE, 1, "a"),
                                              rule(RuleType::Event, GE, 1, "b"),
                                              rule(RuleType::TimerBetween, GE, 2000),
                                              rule(RuleType::ModeActivation, GE, 1, "NA:X")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"NA:X"}).event("a", 1).commit();
    ev.timeline.at(3500).event("b", 1).commit();
    ev.timeline.at(3600).event("a", 1).commit();

    const auto result = ev(def);
    CHECK(result.rules.at(2) == RuleProgress {2500, true});
    CHECK(result.rules.at(3) == RuleProgress {1, true});
    CHECK(result.allSatisfied);
}

TEST_CASE("A single sibling's gaps inside one activation, each judged as it arrives",
          "[achievements]")
{
    // Two targets within 30 s of each other, inside one activation of X
    const auto def = inSession("game-two-quick", {rule(RuleType::Mode, GE, 2, "NA:Target"),
                                                  rule(RuleType::TimerBetween, LE, 30000),
                                                  rule(RuleType::ModeActivation, GE, 1, "NA:X")});
    Evaluator ev;
    ev.timeline.at(0).modes({"NA:Target"}).commit(); // before X: not inside it
    ev.timeline.at(1000).modes({"NA:X"}).commit();
    ev.timeline.at(2000).modes({"NA:X", "NA:Target"}).commit();
    ev.timeline.at(3000).modes({"NA:X"}).commit();
    ev.timeline.at(50000).modes({"NA:X", "NA:Target"}).commit(); // 48 s after the first
    CHECK(ev(def).rules.at(1) == RuleProgress {48000, false});
    CHECK(ev(def).rules.at(2) == RuleProgress {0, false});

    ev.timeline.at(51000).modes({"NA:X"}).commit();
    ev.timeline.at(60000).modes({"NA:X", "NA:Target"}).commit(); // 10 s after the second
    const auto result = ev(def);
    CHECK(result.rules.at(0) == RuleProgress {3, true});
    CHECK(result.rules.at(1) == RuleProgress {10000, true});
    CHECK(result.rules.at(2) == RuleProgress {1, true});
}
