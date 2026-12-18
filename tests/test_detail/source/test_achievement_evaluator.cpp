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

using namespace achievement_test;

namespace {

constexpr auto GE = Comparison::Ge;
constexpr auto LE = Comparison::Le;
constexpr auto EQ = Comparison::Eq;
constexpr auto NE = Comparison::Ne;

/** Evaluates achievements for one player of a timeline, player 1 unless set. */
struct Evaluator {
    Timeline timeline;
    DefinitionSet definitions;
    HeldSet held;
    Baselines baselines;
    CalendarData calendar;
    PlayerNumber player {1};

    Evaluation operator()(const Definition &def) const
    {
        const auto it = baselines.find(def.key);
        const EvaluationContext context {{timeline.facts, player, &calendar},
                                         it == baselines.end() ? nullptr : &it->second,
                                         held,
                                         definitions};
        return evaluate(def, context);
    }
};

} // namespace

TEST_CASE("Billionaires Club: lifetime score", "[achievements]")
{
    const auto def = unlimited("game-bop-billionaires", {rule(RuleType::Score, GE, 1'000'000'000)});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Crossed this session")
    {
        ev.timeline.at(1000).score(1, 1'200'000'000).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {1'200'000'000, true});
    }

    SECTION("Crossed in an earlier session")
    {
        ev.baselines["game-bop-billionaires"].rules[0] = {1'500'000'000, true};
        ev.timeline.at(1000).score(1, 10).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {1'500'000'000, true});
    }

    SECTION("Not yet")
    {
        ev.timeline.at(1000).score(1, 999'999'999).commit();
        CHECK_FALSE(ev(def).allSatisfied);
    }
}

TEST_CASE("Grand Finale: complete the mode", "[achievements]")
{
    const auto def =
            inSession("game-tom-finale", {rule(RuleType::ModeCompleted, GE, 1, "Grand Finale")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"Grand Finale"}).commit();
    CHECK_FALSE(ev(def).allSatisfied); // started is not completed

    ev.timeline.at(2000).modes({}).completed({"Grand Finale"}).commit();
    CHECK(ev(def).allSatisfied);
}

TEST_CASE("Escape the Kraken: a mode matches its reference by body", "[achievements]")
{
    const auto def = unlimited("game-lov-escape-the-kraken",
                               {rule(RuleType::Mode, GE, 1, "NA:Escape the Kraken")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    CHECK_FALSE(ev(def).allSatisfied);

    ev.timeline.at(1000).modes({"MB{blue}:Escape the Kraken"}).commit();
    CHECK(ev(def).allSatisfied);
}

TEST_CASE("Marathon Multiball: one activation for sixty seconds", "[achievements]")
{
    const auto def =
            inSession("game-marathon", {rule(RuleType::TimerMode, GE, 60000, "multiball")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"multiball"}).commit();
    ev.timeline.at(59000).score(1, 10).commit();
    CHECK_FALSE(ev(def).allSatisfied);

    // Still running: judged as soon as it has lasted long enough
    ev.timeline.at(61000).score(1, 20).commit();
    const auto result = ev(def);
    CHECK(result.allSatisfied);
    CHECK(result.rules.at(0).value == 60000);
}

TEST_CASE("Double Trouble: two multiballs within thirty seconds", "[achievements]")
{
    const auto def = inSession("game-double-trouble", {rule(RuleType::Mode, GE, 2, "multiball"),
                                                       rule(RuleType::TimerBetween, LE, 30000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"multiball"}).commit();
    ev.timeline.at(5000).modes({}).commit();

    SECTION("Close together")
    {
        ev.timeline.at(21000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(1) == RuleProgress {20000, true});
    }

    SECTION("Too far apart")
    {
        ev.timeline.at(41000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK_FALSE(result.allSatisfied);
        CHECK(result.rules.at(0).satisfied);
        CHECK(result.rules.at(1) == RuleProgress {40000, false});
    }

    SECTION("On different balls")
    {
        ev.timeline.at(10000).ball(2).commit();
        ev.timeline.at(12000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK(result.rules.at(0).satisfied);
        CHECK_FALSE(result.rules.at(1).satisfied);
    }
}

TEST_CASE("Quick Hands: two different facts close together, either order", "[achievements]")
{
    const auto def =
            inSession("game-quick-hands", {rule(RuleType::Mode, GE, 1, "multiball"),
                                           rule(RuleType::ModeCompleted, GE, 1, "ramp combo"),
                                           rule(RuleType::TimerBetween, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Combo first")
    {
        ev.timeline.at(1000).completed({"ramp combo"}).commit();
        ev.timeline.at(100000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(2).value == 99000);
    }

    SECTION("The tightest window counts")
    {
        ev.timeline.at(1000).modes({"multiball"}).commit();
        ev.timeline.at(2000).modes({}).commit();
        ev.timeline.at(300000).modes({"multiball"}).commit();
        ev.timeline.at(310000).completed({"ramp combo"}).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(2).value == 10000);
    }

    SECTION("Only one of the two happened: no span")
    {
        ev.timeline.at(1000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK_FALSE(result.allSatisfied);
        CHECK(result.rules.at(2) == RuleProgress {0, false}); // qualifier: 0 does not satisfy LE
    }
}

TEST_CASE("Ball One Hero: BALL filters sibling occurrences", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Multiball on ball one")
    {
        const auto def = inSession("game-ball-one", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                     rule(RuleType::Ball, EQ, 1)});
        ev.timeline.at(1000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(1) == RuleProgress {1, true});
    }

    SECTION("Multiball only on ball two")
    {
        const auto def = inSession("game-ball-one", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                     rule(RuleType::Ball, EQ, 1)});
        ev.timeline.at(1000).ball(2).commit();
        ev.timeline.at(2000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK_FALSE(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {0, false});
        CHECK(result.rules.at(1) == RuleProgress {0, false});
    }

    SECTION("Two multiballs on ball one means both")
    {
        const auto def = inSession("game-ball-one-twice", {rule(RuleType::Mode, GE, 2, "multiball"),
                                                           rule(RuleType::Ball, EQ, 1)});
        ev.timeline.at(1000).modes({"multiball"}).commit();
        ev.timeline.at(2000).modes({}).ball(3).commit();
        ev.timeline.at(3000).modes({"multiball"}).commit();
        const auto result = ev(def);
        CHECK_FALSE(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {1, false});
    }
}

TEST_CASE("Iron Wrist: one ball lasting five minutes", "[achievements]")
{
    const auto def = inSession("game-iron-wrist", {rule(RuleType::TimerBall, GE, 300000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(200000).ball(2).commit();
    CHECK_FALSE(ev(def).allSatisfied);
    ev.timeline.at(500000).ball(3).commit();
    CHECK(ev(def).allSatisfied);
}

TEST_CASE("TIMER_BALL GE counts the ball in play", "[achievements]")
{
    const auto def = inSession("game-iron-wrist", {rule(RuleType::TimerBall, GE, 300000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(301000).score(1, 10).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {301000, true}); // it only grows
}

TEST_CASE("TIMER_BALL LE, EQ and NE judge finished balls only (5.5)", "[achievements]")
{
    const auto quick = inSession("game-quick-drain", {rule(RuleType::TimerBall, LE, 10000)});
    const auto exact = inSession("game-exact-ball", {rule(RuleType::TimerBall, EQ, 15000)});
    const auto other = inSession("game-other-ball", {rule(RuleType::TimerBall, NE, 3000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(3000).score(1, 10).commit();

    // The ball in play has not lasted yet: no verdict, so no claim, rather than 3 s
    CHECK(ev(quick).rules.empty());
    CHECK(ev(exact).rules.empty());
    CHECK(ev(other).rules.empty());

    ev.timeline.at(15000).ball(2).commit(); // ball one lasted 15 s
    CHECK(ev(quick).rules.at(0) == RuleProgress {15000, false});
    CHECK(ev(exact).rules.at(0) == RuleProgress {15000, true});
    CHECK(ev(other).rules.at(0) == RuleProgress {15000, true});

    // Ball two, 3 s in, does not meet LE either
    ev.timeline.at(18000).score(1, 20).commit();
    CHECK(ev(quick).rules.at(0) == RuleProgress {15000, false});

    ev.timeline.at(20000).ball(3).commit(); // ball two lasted 5 s
    CHECK(ev(quick).rules.at(0) == RuleProgress {5000, true});
}

TEST_CASE("A turn change or the session's end finishes the ball in play", "[achievements]")
{
    const auto def = inSession("game-quick-drain", {rule(RuleType::TimerBall, LE, 10000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(2000).score(1, 10).commit();
    REQUIRE(ev(def).rules.empty());

    SECTION("Player two's turn begins")
    {
        ev.timeline.at(4000).player(2).commit();
        CHECK(ev(def).rules.at(0) == RuleProgress {4000, true});
    }

    SECTION("The session ends")
    {
        ev.timeline.facts.finish(4000);
        CHECK(ev(def).rules.at(0) == RuleProgress {4000, true});
    }
}

TEST_CASE("A player who has not played yet has no lone timer verdict", "[achievements]")
{
    // Player 2 claimed a seat while player 1 plays (the service evaluates every claimed player)
    const auto quick = inSession("game-quick-drain", {rule(RuleType::TimerBall, LE, 10000)});
    const auto other = inSession("game-other-ball", {rule(RuleType::TimerBall, NE, 3000)});
    const auto shortGame = inSession("game-short", {rule(RuleType::TimerSession, LE, 180000)});
    const auto longBall = inSession("game-long-ball", {rule(RuleType::TimerBall, GE, 300000)});
    Evaluator ev;
    ev.player = 2;
    ev.timeline.at(0).commit();
    ev.timeline.at(3000).score(1, 10).commit();

    CHECK(ev(quick).rules.empty());
    CHECK(ev(other).rules.empty());
    CHECK(ev(longBall).rules.at(0) == RuleProgress {0, false}); // GE as before

    ev.timeline.facts.finish(60000); // the game ends before player 2 plays
    CHECK(ev(quick).rules.empty());
    CHECK(ev(shortGame).rules.empty());
}

TEST_CASE("A stored TIMER_BALL observation gives a verdict while the ball is in play",
          "[achievements]")
{
    const auto def = unlimited("game-quick-drain", {rule(RuleType::TimerBall, LE, 10000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(3000).score(1, 10).commit();
    CHECK(ev(def).rules.empty()); // nothing finished, nothing stored

    SECTION("Met in an earlier session")
    {
        ev.baselines[def.key] = Baseline {true, {{0, RuleProgress {8000, true}}}};
        CHECK(ev(def).rules.at(0) == RuleProgress {8000, true});
    }

    SECTION("Not met yet")
    {
        ev.baselines[def.key] = Baseline {false, {{0, RuleProgress {12000, false}}}};
        CHECK(ev(def).rules.at(0) == RuleProgress {12000, false});
    }
}

TEST_CASE("The Long Haul: any session of thirty minutes", "[achievements]")
{
    const auto def = unlimited("game-long-haul", {rule(RuleType::TimerSession, GE, 1'800'000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(60000).score(1, 1).commit();

    SECTION("Short session, no history")
    {
        CHECK(ev(def).rules.at(0) == RuleProgress {60000, false});
    }

    SECTION("An earlier session was long enough")
    {
        ev.baselines["game-long-haul"].rules[0] = {1'900'000, true};
        CHECK(ev(def).rules.at(0) == RuleProgress {1'900'000, true});
    }
}

TEST_CASE("TIMER_SESSION LE, EQ and NE wait for the session to end (5.5)", "[achievements]")
{
    const auto quick = inSession("game-quick-game", {rule(RuleType::TimerSession, LE, 180000)});
    const auto exact = inSession("game-exact-game", {rule(RuleType::TimerSession, EQ, 120000)});
    const auto other = inSession("game-other-game", {rule(RuleType::TimerSession, NE, 60000)});
    const auto minute = inSession("game-minute-game", {rule(RuleType::TimerSession, GE, 60000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(60000).score(1, 10).commit();

    // Still running: no verdict, rather than one minute; GE observes it, as it only grows
    CHECK(ev(quick).rules.empty());
    CHECK(ev(exact).rules.empty());
    CHECK(ev(other).rules.empty());
    CHECK(ev(minute).rules.at(0) == RuleProgress {60000, true});

    SECTION("Ends in time")
    {
        ev.timeline.facts.finish(120000);
        CHECK(ev(quick).rules.at(0) == RuleProgress {120000, true});
        CHECK(ev(exact).rules.at(0) == RuleProgress {120000, true});
        CHECK(ev(other).rules.at(0) == RuleProgress {120000, true});
    }

    SECTION("Ends too late")
    {
        ev.timeline.facts.finish(200000);
        CHECK(ev(quick).rules.at(0) == RuleProgress {200000, false});
    }

    SECTION("Another player's turn does not end it: the player may come back")
    {
        ev.timeline.at(90000).player(2).commit();
        CHECK(ev(quick).rules.empty());
    }
}

TEST_CASE("A stored TIMER_SESSION observation gives a verdict while the session runs",
          "[achievements]")
{
    const auto def = unlimited("game-quick-game", {rule(RuleType::TimerSession, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(240000).score(1, 10).commit();
    CHECK(ev(def).rules.empty()); // nothing finished, nothing stored

    ev.baselines[def.key] = Baseline {true, {{0, RuleProgress {150000, true}}}};
    CHECK(ev(def).rules.at(0) == RuleProgress {150000, true});

    ev.timeline.facts.finish(300000);
    CHECK(ev(def).rules.at(0) == RuleProgress {150000, true}); // LE keeps the shortest
}

// ---- Timer windows (§5.5): an LE timer beside a rule it times ----------------------------------

TEST_CASE("Quick Start: a multiball within three minutes of its ball's start", "[achievements]")
{
    const auto def = inSession("game-quick-start", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                    rule(RuleType::TimerBall, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    CHECK_FALSE(ev(def).rules.contains(1)); // nothing to time yet

    ev.timeline.at(300000).modes({"multiball"}).commit(); // five minutes into ball one
    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {0, false});
    CHECK_FALSE(e.rules.contains(1));

    // Ball two's clock starts at 0, but the multiball already counted was ball one's
    ev.timeline.at(310000).modes({}).ball(2).commit();
    CHECK_FALSE(ev(def).allSatisfied);

    ev.timeline.at(380000).modes({"multiball"}).commit(); // 70 s into ball two
    e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, true});
    CHECK(e.rules.at(1) == RuleProgress {70000, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("A timer window counts only the facts inside it, one ball at a time", "[achievements]")
{
    const auto def = inSession("game-early-pair", {rule(RuleType::Mode, GE, 2, "m"),
                                                   rule(RuleType::TimerBall, LE, 60000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(10000).modes({"m"}).commit(); // inside
    ev.timeline.at(20000).modes({}).commit();
    ev.timeline.at(90000).modes({"m"}).commit(); // outside

    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, false});
    CHECK_FALSE(e.rules.contains(1)); // timed only once both are inside

    SECTION("Ball two's first activation does not add to ball one's")
    {
        ev.timeline.at(100000).modes({}).ball(2).commit();
        ev.timeline.at(130000).modes({"m"}).commit(); // 30 s into ball two
        e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {1, false});
        CHECK_FALSE(e.allSatisfied);
    }

    SECTION("Two inside ball two")
    {
        ev.timeline.at(100000).modes({}).ball(2).commit();
        ev.timeline.at(110000).modes({"m"}).commit();
        ev.timeline.at(120000).modes({}).commit();
        ev.timeline.at(150000).modes({"m"}).commit(); // 50 s into ball two
        e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {2, true});
        CHECK(e.rules.at(1) == RuleProgress {50000, true});
        CHECK(e.allSatisfied);
    }
}

TEST_CASE("A timer window's siblings must be met together, in one ball", "[achievements]")
{
    const auto def = inSession("game-early-combo", {rule(RuleType::Event, GE, 1, "jackpot"),
                                                    rule(RuleType::Mode, GE, 1, "m"),
                                                    rule(RuleType::TimerBall, LE, 60000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(10000).event("jackpot", 1).commit(); // early in ball one
    ev.timeline.at(100000).ball(2).commit();
    ev.timeline.at(110000).modes({"m"}).commit(); // early in ball two

    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, true});
    CHECK(e.rules.at(1) == RuleProgress {1, true});
    CHECK_FALSE(e.rules.contains(2));
    CHECK_FALSE(e.allSatisfied);

    ev.timeline.at(130000).event("jackpot", 1).commit(); // 30 s into ball two
    e = ev(def);
    CHECK(e.rules.at(2) == RuleProgress {30000, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("A window beside a rule that asks for nothing is met as the ball starts",
          "[achievements]")
{
    // "No multiball in the first 30 s of a ball"
    const auto def = inSession("game-calm-start", {rule(RuleType::Mode, LE, 0, "multiball"),
                                                   rule(RuleType::TimerBall, LE, 30000)});
    Evaluator ev;

    SECTION("Nothing on the first row")
    {
        ev.timeline.at(0).commit();
        ev.timeline.at(10000).modes({"multiball"}).commit(); // too late to undo it
        const auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {0, true});
        CHECK(e.rules.at(1) == RuleProgress {0, true});
        CHECK(e.allSatisfied);
    }

    SECTION("A multiball on the ball's first row")
    {
        ev.timeline.at(0).modes({"multiball"}).commit();
        auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {1, false});
        CHECK_FALSE(e.rules.contains(1));

        ev.timeline.at(50000).modes({}).ball(2).commit(); // ball two starts clean
        e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {0, true});
        CHECK(e.rules.at(1) == RuleProgress {0, true});
        CHECK(e.allSatisfied);
    }
}

TEST_CASE("A window met when one fact happens before another", "[achievements]")
{
    // "A multiball in the first 30 s of a ball, before any wizard mode in it"
    const auto def = inSession("game-multiball-first", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                        rule(RuleType::Mode, LE, 0, "wizard"),
                                                        rule(RuleType::TimerBall, LE, 30000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(5000).modes({"wizard"}).commit();
    ev.timeline.at(10000).modes({"wizard", "multiball"}).commit(); // after the wizard
    CHECK_FALSE(ev(def).allSatisfied);

    ev.timeline.at(60000).modes({}).ball(2).commit(); // ball one's wizard is not ball two's
    ev.timeline.at(68000).modes({"multiball"}).commit();
    ev.timeline.at(70000).modes({"multiball", "wizard"}).commit(); // too late to undo it
    const auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, true});
    CHECK(e.rules.at(1) == RuleProgress {0, true});
    CHECK(e.rules.at(2) == RuleProgress {8000, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("A low score beside a timer window is met on the player's first row", "[achievements]")
{
    const auto def = inSession("game-slow-start", {rule(RuleType::Score, LE, 1000),
                                                   rule(RuleType::TimerBall, LE, 10000)});
    Evaluator ev;
    ev.timeline.at(0).score(1, 0).commit();
    const auto e = ev(def);
    CHECK(e.rules.at(1) == RuleProgress {0, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("A score carried into a ball does not meet a low-score window there", "[achievements]")
{
    const auto def = inSession("game-slow-start", {rule(RuleType::Score, LE, 1000),
                                                   rule(RuleType::TimerBall, LE, 10000)});
    Evaluator ev;
    ev.timeline.at(0).score(1, 5000).commit();
    ev.timeline.at(60000).ball(2).commit();
    const auto e = ev(def);
    CHECK_FALSE(e.rules.contains(1));
    CHECK_FALSE(e.allSatisfied);
}

TEST_CASE("A score is timed on the row it was reached, not carried into the next ball",
          "[achievements]")
{
    const auto def = inSession("game-fast-million", {rule(RuleType::Score, GE, 1'000'000),
                                                     rule(RuleType::TimerBall, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(240000).score(1, 1'200'000).commit(); // four minutes into ball one
    CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

    ev.timeline.at(250000).ball(2).commit(); // the same score, on ball two's first row
    CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

    ev.timeline.at(260000).score(1, 1'300'000).commit(); // a new score, 10 s into ball two
    const auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1'300'000, true});
    CHECK(e.rules.at(1) == RuleProgress {10000, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("A TIMER_SESSION window counts the player's own turns only", "[achievements]")
{
    const auto def =
            inSession("game-fast-million-play", {rule(RuleType::Score, GE, 1'000'000),
                                                 rule(RuleType::TimerSession, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();                        // p1 plays 100 s
    ev.timeline.at(100000).player(2).commit();         // p2 plays 300 s, none of it p1's
    ev.timeline.at(400000).player(1).ball(2).commit(); // p1 again

    SECTION("Reached 160 s into p1's play")
    {
        ev.timeline.at(460000).score(1, 1'000'000).commit();
        const auto e = ev(def);
        CHECK(e.rules.at(1) == RuleProgress {160000, true});
        CHECK(e.allSatisfied);
    }

    SECTION("Reached 220 s into p1's play")
    {
        ev.timeline.at(520000).score(1, 1'000'000).commit();
        const auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {0, false});
        CHECK_FALSE(e.rules.contains(1));
    }
}

TEST_CASE("An activation that starts inside a timer window counts in full", "[achievements]")
{
    const auto score =
            inSession("game-early-jackpot", {rule(RuleType::ModeScore, GE, 500'000, "multiball"),
                                             rule(RuleType::TimerBall, LE, 60000)});
    const auto timer =
            inSession("game-early-marathon", {rule(RuleType::TimerMode, GE, 100000, "multiball"),
                                              rule(RuleType::TimerBall, LE, 60000)});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Started 50 s in, scored and lasted after the window")
    {
        ev.timeline.at(50000).modes({"multiball"}).commit();
        ev.timeline.at(200000).score(1, 600'000).modes({}).commit();
        CHECK(ev(score).rules.at(0) == RuleProgress {600'000, true});
        CHECK(ev(timer).rules.at(0) == RuleProgress {150000, true});
        CHECK(ev(score).allSatisfied);
        CHECK(ev(timer).allSatisfied);
    }

    SECTION("Started 70 s in")
    {
        ev.timeline.at(70000).modes({"multiball"}).commit();
        ev.timeline.at(200000).score(1, 600'000).modes({}).commit();
        CHECK(ev(score).rules.at(0) == RuleProgress {0, false});
        CHECK(ev(timer).rules.at(0) == RuleProgress {0, false});
    }
}

TEST_CASE("A fact must be inside every timer window", "[achievements]")
{
    const auto def = inSession("game-early-twice", {rule(RuleType::Mode, GE, 1, "m"),
                                                    rule(RuleType::TimerBall, LE, 60000),
                                                    rule(RuleType::TimerSession, LE, 120000)});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Early in the ball and in the session")
    {
        ev.timeline.at(30000).modes({"m"}).commit();
        const auto e = ev(def);
        CHECK(e.rules.at(1) == RuleProgress {30000, true});
        CHECK(e.rules.at(2) == RuleProgress {30000, true});
        CHECK(e.allSatisfied);
    }

    SECTION("Early in ball two, but too late in the session")
    {
        ev.timeline.at(100000).ball(2).commit();
        ev.timeline.at(130000).modes({"m"}).commit();
        const auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {0, false});
        CHECK_FALSE(e.rules.contains(1));
        CHECK_FALSE(e.rules.contains(2));
    }
}

TEST_CASE("An unlimited timer window keeps what was stored", "[achievements]")
{
    const auto def = unlimited("game-quick-start-ever", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                         rule(RuleType::TimerBall, LE, 180000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(300000).modes({"multiball"}).commit(); // outside the window
    CHECK_FALSE(ev(def).rules.contains(1)); // nothing inside: no verdict, so nothing is stored

    SECTION("A met window stays met")
    {
        ev.baselines[def.key] =
                Baseline {false, {{0, RuleProgress {1, true}}, {1, RuleProgress {120000, true}}}};
        const auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {1, true});
        CHECK(e.rules.at(1) == RuleProgress {120000, true});
    }

    SECTION("An unmet window stays unmet, though its value is within the limit")
    {
        ev.baselines[def.key] = Baseline {false, {{1, RuleProgress {0, false}}}};
        CHECK(ev(def).rules.at(1) == RuleProgress {0, false});
    }
}

TEST_CASE("An unlimited count beside a timer window keeps its best single window", "[achievements]")
{
    const auto def = unlimited("game-early-pair-ever", {rule(RuleType::Mode, GE, 2, "m"),
                                                        rule(RuleType::TimerBall, LE, 60000)});
    Evaluator ev;
    ev.baselines[def.key] = Baseline {false, {{0, RuleProgress {1, false}}}};
    ev.timeline.at(0).commit();
    ev.timeline.at(10000).modes({"m"}).commit();

    const auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, false}); // not 2: another session's ball
    CHECK_FALSE(e.allSatisfied);
}

TEST_CASE("Beside rules it can't time, an LE timer is judged on its own", "[achievements]")
{
    // SESSION has no instant to time: "drain within 10 s" still waits for the ball to end
    const auto def = unlimited("game-quick-drain-ever", {rule(RuleType::Session, GE, 1),
                                                         rule(RuleType::TimerBall, LE, 10000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(3000).score(1, 10).commit();
    CHECK_FALSE(ev(def).rules.contains(1));

    ev.timeline.at(5000).ball(2).commit();
    CHECK(ev(def).rules.at(1) == RuleProgress {5000, true});
}

TEST_CASE("First try: complete a mode on its only activation", "[achievements]")
{
    const auto def =
            inSession("game-first-try", {rule(RuleType::Mode, EQ, 1, "Grand Finale"),
                                         rule(RuleType::ModeCompleted, GE, 1, "Grand Finale")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"Grand Finale"}).commit();

    SECTION("Completed first time")
    {
        ev.timeline.at(2000).modes({}).completed({"Grand Finale"}).commit();
        CHECK(ev(def).allSatisfied);
    }

    SECTION("Restarted before completing")
    {
        ev.timeline.at(2000).modes({}).commit();
        ev.timeline.at(3000).modes({"Grand Finale"}).commit();
        ev.timeline.at(4000).modes({}).completed({"Grand Finale"}).commit();
        CHECK_FALSE(ev(def).allSatisfied);
    }
}

TEST_CASE("Centurion: the game in progress counts", "[achievements]")
{
    const auto def = unlimited("game-centurion", {rule(RuleType::Session, GE, 100)});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("First game ever resolves to one")
    {
        CHECK(ev(def).rules.at(0) == RuleProgress {1, false});
    }

    SECTION("Hundredth game is decided during it")
    {
        ev.baselines["game-centurion"].rules[0] = {99, false};
        CHECK(ev(def).rules.at(0) == RuleProgress {100, true});
    }
}

TEST_CASE("Spinner Master: event register accumulates for life", "[achievements]")
{
    const auto def = unlimited("game-spinner-master", {rule(RuleType::Event, GE, 10000, "spins")});
    Evaluator ev;
    ev.baselines["game-spinner-master"].rules[0] = {9990, false};
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).event("spins", 7).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {9997, false});
    ev.timeline.at(2000).event("spins", 5).event("spins", -2).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {10000, true});
}

TEST_CASE("An in_session window ignores the stored value", "[achievements]")
{
    const auto def = inSession("game-ten-spins", {rule(RuleType::Event, GE, 10, "spins")});
    Evaluator ev;
    ev.baselines["game-ten-spins"].rules[0] = {9, false};
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).event("spins", 3).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {3, false});
}

TEST_CASE("Stack Attack: two modes together, three times", "[achievements]")
{
    const auto def =
            inSession("game-stack-attack", {rule(RuleType::ModeStack, GE, 3, "multiball,wizard")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    for (int i = 0; i < 3; ++i) {
        ev.timeline.at(1000 + i * 3000).modes({"multiball"}).commit();
        ev.timeline.at(2000 + i * 3000).modes({"multiball", "wizard"}).commit();
        ev.timeline.at(3000 + i * 3000).modes({}).commit();
    }
    CHECK(ev(def).rules.at(0) == RuleProgress {3, true});
}

TEST_CASE("LE rules are not paired implicitly (contract 6.3)", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(190000).score(1, 1).commit(); // a long game, gem X never triggered

    SECTION("The wrong rule set passes for a player who did nothing about gem X")
    {
        const auto wrong =
                inSession("game-taf-gem-wrong", {rule(RuleType::TimerMode, LE, 60000, "gemX"),
                                                 rule(RuleType::TimerSession, GE, 180000)});
        const auto result = ev(wrong);
        CHECK(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {0, true});
    }

    SECTION("The existence rule makes it correct")
    {
        const auto right = inSession("game-taf-gem", {rule(RuleType::Mode, GE, 1, "gemX"),
                                                      rule(RuleType::TimerMode, LE, 60000, "gemX"),
                                                      rule(RuleType::TimerSession, GE, 180000)});
        CHECK_FALSE(ev(right).allSatisfied);
    }
}

TEST_CASE("ACHIEVEMENT rules", "[achievements]")
{
    const auto parent =
            unlimited("game-tom-devotee", {rule(RuleType::Achievement, GE, 1, "game-tom-tenball"),
                                           rule(RuleType::Achievement, GE, 1, "game-tom-spinner")});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Both prerequisites delivered")
    {
        ev.definitions = DefinitionSet {
                {inSession("game-tom-tenball", {rule(RuleType::Mode, GE, 10, "multiball")}),
                 unlimited("game-tom-spinner", {rule(RuleType::Event, GE, 10000, "spins")}),
                 parent}};
        ev.held = {"game-tom-spinner"};
        auto result = ev(parent);
        CHECK_FALSE(result.allSatisfied);
        CHECK(result.rules.at(0) == RuleProgress {0, false});
        CHECK(result.rules.at(1) == RuleProgress {1, true});

        ev.held.insert("game-tom-tenball");
        CHECK(ev(parent).allSatisfied);
    }

    SECTION("A prerequisite not delivered is not judged")
    {
        ev.definitions = DefinitionSet {{parent}};
        ev.held = {"game-tom-tenball", "game-tom-spinner"};
        const auto result = ev(parent);
        CHECK(result.rules.empty());
        CHECK_FALSE(result.allSatisfied);
    }
}

TEST_CASE("Never happened means zero", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();

    CHECK(ev(inSession("a", {rule(RuleType::Mode, GE, 1, "x")})).rules.at(0)
          == RuleProgress {0, false});
    CHECK(ev(inSession("b", {rule(RuleType::TimerMode, LE, 60000, "x")})).rules.at(0)
          == RuleProgress {0, true});
    CHECK(ev(inSession("c", {rule(RuleType::Event, Comparison::Ne, 1, "x")})).rules.at(0)
          == RuleProgress {0, true});
}

TEST_CASE("Scores beyond 32 bits", "[achievements]")
{
    const auto def = inSession("game-big", {rule(RuleType::Score, GE, 5'000'000'000)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).score(1, 5'000'000'001).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {5'000'000'001, true});
}

TEST_CASE("Observation value is the best one for the predicate", "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"m"}).commit();
    ev.timeline.at(11000).modes({}).commit(); // 10 s
    ev.timeline.at(12000).modes({"m"}).commit();
    ev.timeline.at(15000).modes({}).commit(); // 3 s

    CHECK(ev(inSession("ge", {rule(RuleType::TimerMode, GE, 60000, "m")})).rules.at(0).value
          == 10000);
    CHECK(ev(inSession("le", {rule(RuleType::TimerMode, LE, 5000, "m")})).rules.at(0)
          == RuleProgress {3000, true});
    CHECK(ev(inSession("eq", {rule(RuleType::TimerMode, EQ, 10000, "m")})).rules.at(0)
          == RuleProgress {10000, true});
}

TEST_CASE("Multiball Millions: points from one multiball do not add to the next", "[achievements]")
{
    const auto def =
            inSession("game-mb-millions", {rule(RuleType::ModeScore, GE, 50'000'000, "multiball")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"multiball"}).commit();
    ev.timeline.at(2000).score(1, 30'000'000).modes({}).commit();
    ev.timeline.at(3000).modes({"multiball"}).commit();
    ev.timeline.at(4000).score(1, 60'000'000).modes({}).commit();

    const auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {30'000'000, false});
    CHECK_FALSE(e.allSatisfied);
}

TEST_CASE("A running mode counts toward GE, and GE keeps what it met", "[achievements]")
{
    const auto def =
            inSession("game-mb-ten", {rule(RuleType::ModeScore, GE, 10'000'000, "multiball")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"multiball"}).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

    ev.timeline.at(2000).score(1, 12'000'000).commit();
    CHECK(ev(def).allSatisfied);

    ev.timeline.at(3000).score(1, 9'000'000).modes({}).commit(); // closes lower
    CHECK(ev(def).rules.at(0) == RuleProgress {12'000'000, true});
}

TEST_CASE("LE, EQ and NE wait for a mode to close", "[achievements]")
{
    const auto smallMultiball =
            inSession("game-mb-small", {rule(RuleType::ModeScore, LE, 999'999, "multiball"),
                                        rule(RuleType::Mode, GE, 1, "multiball")});
    Evaluator ev;
    ev.timeline.at(0).commit();

    SECTION("Never activated: 0, and the pairing fails")
    {
        const auto e = ev(smallMultiball);
        CHECK(e.rules.at(0) == RuleProgress {0, true});
        CHECK(e.rules.at(1) == RuleProgress {0, false});
        CHECK_FALSE(e.allSatisfied);
    }

    SECTION("Running: no verdict, so no claim, rather than 0")
    {
        ev.timeline.at(1000).modes({"multiball"}).commit();
        const auto e = ev(smallMultiball);
        CHECK_FALSE(e.rules.contains(0));
        CHECK(e.rules.at(1) == RuleProgress {1, true});
        CHECK_FALSE(e.allSatisfied);

        for (const auto comparison : {EQ, NE}) {
            const auto other = inSession("game-mb-other",
                                         {rule(RuleType::ModeScore, comparison, 5, "multiball")});
            CHECK(ev(other).rules.empty());
        }
    }

    SECTION("Closed: judged on its gain")
    {
        ev.timeline.at(1000).modes({"multiball"}).commit();
        ev.timeline.at(2000).score(1, 400'000).modes({}).commit();
        CHECK(ev(smallMultiball).allSatisfied);
    }

    SECTION("Running again after a closed one: judged on the closed one")
    {
        ev.timeline.at(1000).modes({"multiball"}).commit();
        ev.timeline.at(2000).score(1, 400'000).modes({}).commit();
        ev.timeline.at(3000).modes({"multiball"}).commit();
        ev.timeline.at(4000).score(1, 5'000'000).commit();
        CHECK(ev(smallMultiball).rules.at(0) == RuleProgress {400'000, true});
    }
}

TEST_CASE("Stacked modes are scored independently", "[achievements]")
{
    const auto multiball = inSession("a", {rule(RuleType::ModeScore, GE, 1'000, "multiball")});
    const auto wizard = inSession("b", {rule(RuleType::ModeScore, GE, 1'000, "wizard")});
    Evaluator ev;
    ev.timeline.at(0).modes({"multiball"}).commit();
    ev.timeline.at(1000).modes({"multiball", "wizard"}).commit();
    ev.timeline.at(2000).score(1, 1'500).commit(); // one shot, counted in full by both

    CHECK(ev(multiball).rules.at(0) == RuleProgress {1'500, true});
    CHECK(ev(wizard).rules.at(0) == RuleProgress {1'500, true});
}

TEST_CASE("An unlimited MODE_SCORE merges with the best gain before", "[achievements]")
{
    const auto def =
            unlimited("game-mb-best", {rule(RuleType::ModeScore, GE, 50'000'000, "multiball")});
    Evaluator ev;
    ev.baselines["game-mb-best"] = Baseline {false, {{0, RuleProgress {40'000'000, false}}}};
    ev.timeline.at(0).modes({"multiball"}).commit();
    ev.timeline.at(1000).score(1, 55'000'000).modes({}).commit();

    CHECK(ev(def).rules.at(0) == RuleProgress {55'000'000, true});
}

TEST_CASE("Cousin It: MODE_SCORE on a BS mode in the bonus scores the value it shows",
          "[achievements]")
{
    const auto cousinIt = inSession(
            "game-taf-cousin", {rule(RuleType::ModeScore, GE, 20'000'000, "BS:COUSIN IT BONUS")});
    const auto shown =
            inSession("game-taf-cousin-seen", {rule(RuleType::Mode, GE, 1, "BS:COUSIN IT BONUS")});
    Evaluator ev;
    ev.timeline.at(0).score(1, 3'000'000).commit();
    // The end-of-ball bonus counts Cousin It up while every bonus line adds to the score
    ev.timeline.at(1000).score(1, 4'000'000).modes({"BS5000000:COUSIN IT BONUS"}).commit();
    ev.timeline.at(2000).score(1, 4'100'000).modes({"BS20150000:COUSIN IT BONUS"}).commit();
    ev.timeline.at(3000).score(1, 4'200'000).modes({}).ball(2).commit();

    CHECK(ev(cousinIt).rules.at(0) == RuleProgress {20'150'000, true});
    CHECK(ev(shown).rules.at(0) == RuleProgress {1, true}); // counting up is one activation
}

TEST_CASE("End of Line: MODE_SCORE on a BS mode shown mid-ball scores the value it shows",
          "[achievements]")
{
    const auto def = inSession("game-tron-eol",
                               {rule(RuleType::ModeScore, GE, 500'000, "BS:End of Line Value")});
    Evaluator ev;
    ev.timeline.at(0).score(1, 1'000).commit();
    ev.timeline.at(1000).score(1, 1'100).modes({"BS850000:End of Line Value"}).commit();

    CHECK(ev(def).rules.at(0) == RuleProgress {850'000, true}); // met while still on screen
}

TEST_CASE("MODE_SCORE LE on a BS mode ignores the score's change", "[achievements]")
{
    const auto def = inSession("game-small-bonus",
                               {rule(RuleType::ModeScore, LE, 1'000, "BS:COUSIN IT BONUS")});
    Evaluator ev;
    ev.timeline.at(0).modes({"BS500:COUSIN IT BONUS"}).commit();
    ev.timeline.at(1000).score(1, 1'000'000).modes({}).commit();

    CHECK(ev(def).rules.at(0) == RuleProgress {500, true});
}

// ---- CALENDAR (§5.5.2), in Chicago in late October 2026 (CDT, UTC-5) ---------------------------

namespace {

/** The UTC instant of Chicago local time @p hour:@p minute on @p date, in October 2026. */
int64_t cdt(CivilDate date, int64_t hour, int64_t minute)
{
    return daysFromCivil(date) * MS_PER_DAY + (hour + 5) * 3'600'000 + minute * 60'000;
}

constexpr CivilDate TUESDAY {2026, 10, 27};
constexpr CivilDate WEDNESDAY {2026, 10, 28};
constexpr CivilDate FRIDAY {2026, 10, 30};
constexpr CivilDate HALLOWEEN {2026, 10, 31}; // a Saturday

/** An evaluator judging calendar conditions in Chicago. */
Evaluator inChicago()
{
    Evaluator ev;
    ev.calendar.timezone = "America/Chicago";
    ev.calendar.offsets = UtcOffsetTable::create(
            {{1767225600000, -21600}, {1772956800000, -18000}, {1793516400000, -21600}});
    return ev;
}

Rule calendar(const char *condition, int64_t target = 1)
{
    return rule(RuleType::Calendar, GE, target, condition);
}

} // namespace

TEST_CASE("Hump Day Wizard: a mode started on a Wednesday", "[achievements]")
{
    const auto def = inSession("game-wiz-hump",
                               {rule(RuleType::Mode, GE, 1, "wizard"), calendar("weekday=WED")});
    auto ev = inChicago();
    ev.timeline.at(cdt(TUESDAY, 23, 50)).commit();
    ev.timeline.at(cdt(TUESDAY, 23, 59)).modes({"wizard"}).commit(); // started on Tuesday
    ev.timeline.at(cdt(WEDNESDAY, 0, 10)).modes({}).commit();

    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {0, false});
    CHECK(e.rules.at(1) == RuleProgress {0, false});

    ev.timeline.at(cdt(WEDNESDAY, 0, 20)).modes({"wizard"}).commit();
    e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, true});
    CHECK(e.rules.at(1) == RuleProgress {1, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("Midnight Multiball: a mode running at midnight", "[achievements]")
{
    const auto def = inSession("game-mb-midnight", {rule(RuleType::Mode, GE, 1, "multiball"),
                                                    calendar("active:time=00:00-00:01")});
    auto ev = inChicago();
    ev.timeline.at(cdt(FRIDAY, 23, 58)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(FRIDAY, 23, 59)).commit();
    CHECK_FALSE(ev(def).allSatisfied);

    // Recognised at the first commit at or after midnight, though no row fell inside the window
    ev.timeline.at(cdt(HALLOWEEN, 0, 3)).modes({}).commit();
    CHECK(ev(def).allSatisfied);

    SECTION("Without active:, it had to start inside the window")
    {
        const auto started = inSession(
                "x", {rule(RuleType::Mode, GE, 1, "multiball"), calendar("time=00:00-00:01")});
        CHECK_FALSE(ev(started).allSatisfied);
    }
}

TEST_CASE("Trick or Treat: alone, CALENDAR means played during", "[achievements]")
{
    const auto def = inSession("game-halloween", {calendar("date=10-31")});
    auto ev = inChicago();
    ev.timeline.at(cdt(FRIDAY, 23, 50)).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

    // A turn that runs past midnight is play on Halloween, whenever its rows fell
    ev.timeline.at(cdt(HALLOWEEN, 0, 5)).score(1, 10).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {1, true});
}

TEST_CASE("Turkey Week Regular: four sessions in a named window, for life", "[achievements]")
{
    const auto def = unlimited("game-turkey", {calendar("window=thanksgiving-week", 4)});
    auto ev = inChicago();
    ev.calendar.ranges["window=thanksgiving-week"] = {
            {cdt(HALLOWEEN, 0, 0), cdt(HALLOWEEN, 12, 0)}};
    ev.baselines["game-turkey"] = Baseline {false, {{0, RuleProgress {3, false}}}};

    ev.timeline.at(cdt(FRIDAY, 22, 0)).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {3, false});

    ev.timeline.at(cdt(HALLOWEEN, 1, 0)).commit();
    ev.timeline.at(cdt(HALLOWEEN, 2, 0)).ball(2).commit(); // more play: still one session
    CHECK(ev(def).rules.at(0) == RuleProgress {4, true});
}

TEST_CASE("Expo Jackpots: only occurrences inside the window count", "[achievements]")
{
    const auto def = inSession("game-expo-jackpots", {rule(RuleType::Event, GE, 3, "jackpot"),
                                                      calendar("event=expo-2026")});
    auto ev = inChicago();
    ev.calendar.ranges["event=expo-2026"] = {{cdt(HALLOWEEN, 9, 0), cdt(HALLOWEEN, 18, 0)}};

    ev.timeline.at(cdt(HALLOWEEN, 8, 50)).event("jackpot", 2).commit(); // before the expo opens
    ev.timeline.at(cdt(HALLOWEEN, 9, 10)).event("jackpot", 1).commit();
    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {1, false});
    CHECK(e.rules.at(1) == RuleProgress {1, true}); // counted though the sibling isn't met yet

    ev.timeline.at(cdt(HALLOWEEN, 9, 20)).event("jackpot", 2).commit();
    CHECK(ev(def).allSatisfied);
}

TEST_CASE("Midnight Millions: one activation, at midnight, worth the target", "[achievements]")
{
    const auto def = inSession("game-mb-midnight-millions",
                               {rule(RuleType::ModeScore, GE, 10'000'000, "multiball"),
                                calendar("active:time=00:00-00:01")});
    auto ev = inChicago();
    ev.timeline.at(cdt(FRIDAY, 21, 0)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(FRIDAY, 21, 5)).score(1, 20'000'000).modes({}).commit(); // too early
    ev.timeline.at(cdt(FRIDAY, 23, 59)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(HALLOWEEN, 0, 2)).score(1, 22'000'000).modes({}).commit();

    const auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {2'000'000, false});
    CHECK(e.rules.at(1) == RuleProgress {1, true});
    CHECK_FALSE(e.allSatisfied);
}

TEST_CASE("Halloween Million: only the player's own rows inside the window", "[achievements]")
{
    const auto def = inSession("game-halloween-million",
                               {rule(RuleType::Score, GE, 1'000'000), calendar("date=10-31")});

    SECTION("A score reached the evening before counts once the player has a row after midnight")
    {
        auto ev = inChicago();
        ev.timeline.at(cdt(FRIDAY, 23, 50)).score(1, 1'500'000).commit();
        CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

        ev.timeline.at(cdt(HALLOWEEN, 0, 1)).commit();
        CHECK(ev(def).allSatisfied);
    }

    SECTION("A game crossing into 1 November counts only the score before midnight")
    {
        auto ev = inChicago();
        ev.timeline.at(cdt(HALLOWEEN, 23, 50)).score(1, 500'000).commit();
        ev.timeline.at(cdt({2026, 11, 1}, 0, 5)).score(1, 2'000'000).commit();
        CHECK(ev(def).rules.at(0) == RuleProgress {500'000, false});
    }

    SECTION("Another player's rows never count")
    {
        auto ev = inChicago();
        ev.timeline.at(cdt(FRIDAY, 23, 50)).score(1, 1'500'000).commit();
        ev.timeline.at(cdt(HALLOWEEN, 0, 5)).player(2).score(2, 10).commit();
        const auto e = ev(def);
        CHECK(e.rules.at(0) == RuleProgress {0, false});
        CHECK(e.rules.at(1) == RuleProgress {0, false});
    }
}

TEST_CASE("Monster Mash: a mode started in the window counts in full", "[achievements]")
{
    const auto def = unlimited("game-monster-mash", {rule(RuleType::ModeScore, GE, 1, "multiball"),
                                                     calendar("date=10-31")});
    auto ev = inChicago();
    ev.timeline.at(cdt(HALLOWEEN, 23, 59)).modes({"multiball"}).commit();
    ev.timeline.at(cdt({2026, 11, 1}, 0, 30)).score(1, 9'000'000).modes({}).commit();

    CHECK(ev(def).rules.at(0) == RuleProgress {9'000'000, true}); // points after midnight too
}

TEST_CASE("Beside CALENDAR, MODE_SCORE waits for a qualifying activation to close",
          "[achievements]")
{
    const auto def = inSession("game-mb-small-halloween",
                               {rule(RuleType::ModeScore, LE, 999'999, "multiball"),
                                rule(RuleType::Mode, GE, 1, "multiball"), calendar("date=10-31")});
    auto ev = inChicago();
    ev.timeline.at(cdt(FRIDAY, 22, 0)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(FRIDAY, 22, 5)).score(1, 100).modes({}).commit(); // closed, not Halloween
    ev.timeline.at(cdt(HALLOWEEN, 0, 5)).modes({"multiball"}).commit();  // running, Halloween

    const auto e = ev(def);
    CHECK_FALSE(e.rules.contains(0)); // the earlier one does not decide it
    CHECK(e.rules.at(1) == RuleProgress {1, true});
    CHECK(e.rules.at(2) == RuleProgress {1, true});
    CHECK_FALSE(e.allSatisfied);
}

TEST_CASE("TIMER_MODE beside CALENDAR times qualifying activations only", "[achievements]")
{
    const auto def =
            inSession("game-mb-long-halloween",
                      {rule(RuleType::TimerMode, GE, 60'000, "multiball"), calendar("date=10-31")});
    auto ev = inChicago();
    ev.timeline.at(cdt(FRIDAY, 22, 0)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(FRIDAY, 22, 5)).modes({}).commit(); // five minutes, on the 30th
    ev.timeline.at(cdt(HALLOWEEN, 0, 5)).modes({"multiball"}).commit();
    ev.timeline.at(cdt(HALLOWEEN, 0, 5) + 30'000).modes({}).commit();

    CHECK(ev(def).rules.at(0) == RuleProgress {30'000, false});
}

TEST_CASE("SCORE beside a timer window and CALENDAR counts only scores inside both",
          "[achievements]")
{
    const auto def = inSession("game-expo-quick-score",
                               {rule(RuleType::Score, GE, 1000),
                                rule(RuleType::TimerBall, LE, 60'000), calendar("event=expo")});
    auto ev = inChicago();
    ev.calendar.ranges["event=expo"] = {{cdt(HALLOWEEN, 9, 0), cdt(HALLOWEEN, 18, 0)}};
    ev.timeline.at(cdt(HALLOWEEN, 8, 59)).commit(); // ball 1, before the expo
    ev.timeline.at(cdt(HALLOWEEN, 8, 59) + 30'000).score(1, 1500).commit(); // in the window only
    ev.timeline.at(cdt(HALLOWEEN, 9, 5)).score(1, 2000).commit();           // in the expo only
    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {0, false});
    CHECK(e.rules.at(2) == RuleProgress {0, false});
    CHECK_FALSE(e.allSatisfied);

    ev.timeline.at(cdt(HALLOWEEN, 9, 10)).ball(2).commit();
    ev.timeline.at(cdt(HALLOWEEN, 9, 10) + 20'000).score(1, 3000).commit(); // inside both
    e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {3000, true});
    CHECK(e.rules.at(1) == RuleProgress {20'000, true});
    CHECK(e.allSatisfied);
}

TEST_CASE("CALENDAR is not judged on an unsynchronised clock", "[achievements]")
{
    const auto def = inSession("game-wiz-hump",
                               {rule(RuleType::Mode, GE, 1, "wizard"), calendar("weekday=WED")});
    const auto plain = inSession("game-wiz", {rule(RuleType::Mode, GE, 1, "wizard")});
    auto ev = inChicago();

    ev.timeline.at(cdt(WEDNESDAY, 10, 0)).synchronised(false).modes({"wizard"}).commit();
    CHECK(ev(def).rules.empty()); // nothing judged, so nothing reported or claimed
    CHECK(ev(plain).allSatisfied);

    // Once synchronised it is judged again, but the earlier period never qualifies
    ev.timeline.at(cdt(WEDNESDAY, 10, 5)).synchronised(true).modes({}).commit();
    auto e = ev(def);
    CHECK(e.rules.at(0) == RuleProgress {0, false});
    CHECK(e.rules.at(1) == RuleProgress {0, false});

    ev.timeline.at(cdt(WEDNESDAY, 10, 10)).modes({"wizard"}).commit();
    CHECK(ev(def).allSatisfied);
}

// ---- Any-of lists (§5.3, §5.4)
// -------------------------------------------------------------------

TEST_CASE("Any TRON Mode: any listed mode counts", "[achievements]")
{
    const auto def = inSession(
            "game-tron-any-mode",
            {rule(RuleType::Mode, GE, 1, "NA:Double Scoring|NA:Super Pops|NA:Super Spinners")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {0, false});

    ev.timeline.at(1000).modes({"NA{blue}:Super Pops"}).commit(); // matched by body
    CHECK(ev(def).rules.at(0) == RuleProgress {1, true});
}

TEST_CASE("TRON Century: the listed modes' starts add up", "[achievements]")
{
    const auto def = unlimited(
            "game-tron-century",
            {rule(RuleType::Mode, GE, 100, "NA:Double Scoring|NA:Super Pops|NA:Super Spinners")});
    Evaluator ev;
    ev.baselines[def.key] = Baseline {false, {{0, RuleProgress {97, false}}}};
    ev.timeline.at(0).commit();

    // Two listed modes activated on the same row count 2
    ev.timeline.at(1000).modes({"NA:Double Scoring", "NA:Super Pops"}).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {99, false});

    // A change of colour alone is not a new activation
    ev.timeline.at(2000).modes({"NA{red}:Double Scoring", "NA:Super Pops"}).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {99, false});

    ev.timeline.at(3000).modes({"NA:Super Spinners"}).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {100, true});
}

TEST_CASE("A TIMER_MODE list observes one duration per activation", "[achievements]")
{
    const auto def = inSession("game-quick-mode", {rule(RuleType::TimerMode, LE, 60000, "A|B")});
    Evaluator ev;
    ev.timeline.at(0).commit();

    // Only an open activation: no verdict, rather than the 0 of a mode that never ran
    ev.timeline.at(1000).modes({"A"}).commit();
    CHECK_FALSE(ev(def).rules.contains(0));

    ev.timeline.at(5000).modes({"A", "B"}).commit();
    ev.timeline.at(15000).modes({"A"}).commit(); // B lasted 10 s
    CHECK(ev(def).rules.at(0) == RuleProgress {10000, true});
}

TEST_CASE("A single TIMER_MODE rule judges LE only on closed activations (5.5)", "[achievements]")
{
    const auto def = inSession("game-short-mode", {rule(RuleType::TimerMode, LE, 5000, "m")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"m"}).commit();
    ev.timeline.at(3000).commit();
    CHECK_FALSE(ev(def).rules.contains(0)); // running for 2 s must not satisfy it

    ev.timeline.at(9000).modes({}).commit();
    CHECK(ev(def).rules.at(0) == RuleProgress {8000, false});

    // GE still observes the running one, which only grows
    const auto ge = inSession("game-long-mode", {rule(RuleType::TimerMode, GE, 5000, "m")});
    ev.timeline.at(10000).modes({"m"}).commit();
    ev.timeline.at(16000).commit();
    CHECK(ev(ge).rules.at(0) == RuleProgress {8000, true});
}

TEST_CASE("A MODE_SCORE list scores each activation alone", "[achievements]")
{
    const auto def = inSession("game-big-mode", {rule(RuleType::ModeScore, GE, 1000, "A|B")});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"A"}).commit();
    ev.timeline.at(2000).score(1, 600).modes({}).commit();
    ev.timeline.at(3000).modes({"B"}).commit();
    ev.timeline.at(4000).score(1, 1400).modes({}).commit();

    // 600 and 800, never 1400
    CHECK(ev(def).rules.at(0) == RuleProgress {800, false});
}

TEST_CASE("An ACHIEVEMENT list is decided only by the keys that settle it (7.7)", "[achievements]")
{
    Evaluator ev;
    ev.definitions = DefinitionSet {{inSession("game-a", {rule(RuleType::Mode, GE, 1, "a")}),
                                     inSession("game-b", {rule(RuleType::Mode, GE, 1, "b")})}};
    ev.timeline.at(0).commit();

    const auto delivered =
            unlimited("game-parent", {rule(RuleType::Achievement, GE, 1, "game-a|game-b")});
    const auto partly =
            unlimited("game-partly", {rule(RuleType::Achievement, GE, 1, "game-a|game-z")});

    SECTION("Every key delivered, none held: unheld")
    {
        CHECK(ev(delivered).rules.at(0) == RuleProgress {0, false});
        CHECK_FALSE(ev(partly).rules.contains(0)); // game-z might be held: the server decides
    }

    SECTION("A delivered key held settles it, whatever else is listed")
    {
        ev.held = {"game-a"};
        CHECK(ev(delivered).rules.at(0) == RuleProgress {1, true});
        CHECK(ev(partly).rules.at(0) == RuleProgress {1, true});
    }

    SECTION("A held key that was not delivered settles nothing")
    {
        ev.held = {"game-z"};
        CHECK_FALSE(ev(partly).rules.contains(0));
    }
}

TEST_CASE("A stored observation gives a verdict while the only activations still run",
          "[achievements]")
{
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"A"}).commit();
    ev.timeline.at(5000).score(1, 900).commit();

    const auto timer = unlimited("game-quick-mode", {rule(RuleType::TimerMode, LE, 10000, "A|B")});
    const auto score = unlimited("game-small-mode", {rule(RuleType::ModeScore, LE, 1000, "A")});
    CHECK_FALSE(ev(timer).rules.contains(0)); // nothing closed, nothing stored: no verdict
    CHECK_FALSE(ev(score).rules.contains(0));

    ev.baselines[timer.key] = Baseline {true, {{0, RuleProgress {8000, true}}}};
    ev.baselines[score.key] = Baseline {false, {{0, RuleProgress {1500, false}}}};
    CHECK(ev(timer).rules.at(0) == RuleProgress {8000, true});
    CHECK(ev(score).rules.at(0) == RuleProgress {1500, false});
}

TEST_CASE("A TIMER_BETWEEN span that met the rule stays met, whatever comes after",
          "[achievements]")
{
    // At least 2 s between `a` and `b`: met at 2.5 s, then a later `a` shortens the span to 0.1 s
    const auto apart = inSession("game-apart", {rule(RuleType::Event, GE, 1, "a"),
                                                rule(RuleType::Event, GE, 1, "b"),
                                                rule(RuleType::TimerBetween, GE, 2000)});
    const auto close = inSession("game-close", {rule(RuleType::Event, GE, 1, "a"),
                                                rule(RuleType::Event, GE, 1, "b"),
                                                rule(RuleType::TimerBetween, LE, 500)});
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).event("a", 1).commit();
    ev.timeline.at(3500).event("b", 1).commit();
    CHECK(ev(apart).rules.at(2) == RuleProgress {2500, true});
    CHECK(ev(close).rules.at(2) == RuleProgress {2500, false});

    ev.timeline.at(3600).event("a", 1).commit();
    CHECK(ev(apart).rules.at(2) == RuleProgress {2500, true}); // GE keeps the longest
    CHECK(ev(close).rules.at(2) == RuleProgress {100, true});  // LE the shortest
}

TEST_CASE("Each time TIMER_BETWEEN's siblings come together, that span is observed",
          "[achievements]")
{
    // a and b together within 0.1 s, then again 15 s apart: GE finds the longest, LE the shortest
    const auto apart = inSession("game-far-apart", {rule(RuleType::Event, GE, 1, "a"),
                                                    rule(RuleType::Event, GE, 1, "b"),
                                                    rule(RuleType::TimerBetween, GE, 10000)});
    const auto close = inSession("game-close", {rule(RuleType::Event, GE, 1, "a"),
                                                rule(RuleType::Event, GE, 1, "b"),
                                                rule(RuleType::TimerBetween, LE, 500)});
    Evaluator ev;
    ev.timeline.at(0).event("a", 1).commit();
    ev.timeline.at(100).event("b", 1).commit();
    ev.timeline.at(5000).event("a", 1).commit();
    ev.timeline.at(20000).event("b", 1).commit();

    CHECK(ev(apart).rules.at(2) == RuleProgress {15000, true});
    CHECK(ev(close).rules.at(2) == RuleProgress {100, true});
}

TEST_CASE("A list's activations are judged in the order they happened", "[achievements]")
{
    // Y runs first, then X: with no match, EQ reports the latest, whatever order the list names
    Evaluator ev;
    ev.timeline.at(0).commit();
    ev.timeline.at(1000).modes({"Y"}).commit();
    ev.timeline.at(3000).score(1, 200).modes({}).commit(); // Y: 2 s, gain 200
    ev.timeline.at(4000).modes({"X"}).commit();
    ev.timeline.at(5000).score(1, 500).modes({}).commit(); // X: 1 s, gain 300

    for (const auto *list : {"X|Y", "Y|X"}) {
        CAPTURE(list);
        CHECK(ev(inSession("s", {rule(RuleType::ModeScore, EQ, 1000, list)})).rules.at(0)
              == RuleProgress {300, false});
        CHECK(ev(inSession("t", {rule(RuleType::TimerMode, EQ, 9999, list)})).rules.at(0)
              == RuleProgress {1000, false});
    }
}

TEST_CASE("A TIMER_BETWEEN set forms once: a later occurrence of a sibling that already completed "
          "it starts the next one",
          "[achievements]")
{
    const auto le = [](const char *key) {
        return inSession(key, {rule(RuleType::Event, GE, 1, "a"), rule(RuleType::Event, GE, 1, "b"),
                               rule(RuleType::TimerBetween, LE, 50)});
    };
    const auto ge = [](const char *key) {
        return inSession(key, {rule(RuleType::Event, GE, 1, "a"), rule(RuleType::Event, GE, 1, "b"),
                               rule(RuleType::TimerBetween, GE, 50)});
    };
    Evaluator ev;

    SECTION("a@0 b@100 a@101: LE by b and the second a, GE by the first a and b")
    {
        ev.timeline.at(0).event("a", 1).commit();
        ev.timeline.at(100).event("b", 1).commit();
        ev.timeline.at(101).event("a", 1).commit();
        CHECK(ev(le("le")).rules.at(2) == RuleProgress {1, true});
        CHECK(ev(ge("ge")).rules.at(2) == RuleProgress {100, true});
    }

    SECTION("a@0 b@1 b@1000: b@1 already paired a@0, so b@1000 forms nothing")
    {
        ev.timeline.at(0).event("a", 1).commit();
        ev.timeline.at(1).event("b", 1).commit();
        ev.timeline.at(1000).event("b", 1).commit();
        CHECK(ev(ge("ge")).rules.at(2) == RuleProgress {1, false});

        ev.timeline.at(1100).event("a", 1).commit(); // pairs b@1000
        CHECK(ev(ge("ge")).rules.at(2) == RuleProgress {100, true});
    }

    SECTION("b@0 a@1 b@1000: a@1 pairs b@1000")
    {
        ev.timeline.at(0).event("b", 1).commit();
        ev.timeline.at(1).event("a", 1).commit();
        ev.timeline.at(1000).event("b", 1).commit();
        CHECK(ev(ge("ge")).rules.at(2) == RuleProgress {999, true});
    }
}

TEST_CASE("Occurrences on rows that share a millisecond form spans in row order", "[achievements]")
{
    // a@0, then b and another a on later rows of the same millisecond: b pairs the first a
    const auto def = inSession("game-apart-tie", {rule(RuleType::Event, GE, 1, "a"),
                                                  rule(RuleType::Event, GE, 1, "b"),
                                                  rule(RuleType::TimerBetween, GE, 1000)});
    Evaluator ev;
    ev.timeline.at(0).event("a", 1).commit();
    ev.timeline.at(1000).event("b", 1).commit();
    CHECK(ev(def).rules.at(2) == RuleProgress {1000, true});

    ev.timeline.at(1000).event("a", 1).commit();
    CHECK(ev(def).rules.at(2) == RuleProgress {1000, true}); // still met
}
