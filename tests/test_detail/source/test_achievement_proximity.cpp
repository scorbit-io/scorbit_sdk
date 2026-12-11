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
#include <../source/achievements/unlock_proximity.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace achievement_test;

TEST_CASE("Unlock proximity", "[achievements]")
{
    const auto spins = rule(RuleType::Event, Comparison::Ge, 100, "spins");
    const auto balloon = rule(RuleType::Mode, Comparison::Ge, 1, "balloon");
    const auto drainLe = rule(RuleType::Event, Comparison::Le, 2, "drains");

    SECTION("A >= rule scores its share of the target")
    {
        const auto definition = inSession("a", {spins});
        CHECK(unlockProximity(definition, {{0, {50, false}}}).score == Catch::Approx(0.5));
        CHECK_FALSE(unlockProximity(definition, {{0, {79, false}}}).imminent);
        CHECK(unlockProximity(definition, {{0, {80, false}}}).imminent);
    }

    SECTION("An unlock already decided is not near: nothing remains to fetch ahead for")
    {
        const auto definition = inSession("a", {spins});
        const auto proximity = unlockProximity(definition, {{0, {100, true}}});
        CHECK(proximity.score == Catch::Approx(1.0));
        CHECK_FALSE(proximity.imminent);
    }

    SECTION("A yes-or-no rule alone is never near: nothing tells it is close")
    {
        CHECK_FALSE(unlockProximity(inSession("a", {drainLe}), {{0, {1, false}}}).imminent);
        CHECK_FALSE(unlockProximity(inSession("a", {balloon}), {{0, {0, false}}}).imminent);
    }

    SECTION("One yes-or-no rule left of several is near")
    {
        const auto definition = inSession("a", {spins, balloon});
        CHECK(unlockProximity(definition, {{0, {100, true}}, {1, {0, false}}}).imminent);
        CHECK(unlockProximity(definition, {{0, {100, true}}, {1, {0, false}}}).score
              == Catch::Approx(0.5));
        CHECK(unlockProximity(definition, {{0, {85, false}}, {1, {0, false}}}).imminent);
        CHECK_FALSE(unlockProximity(definition, {{0, {10, false}}, {1, {0, false}}}).imminent);

        const auto twoLeft = inSession("a", {spins, balloon, drainLe});
        CHECK_FALSE(unlockProximity(twoLeft, {{0, {100, true}}, {1, {0, false}}, {2, {5, false}}})
                            .imminent);
    }

    SECTION("Several rules left are near only when each is close")
    {
        const auto definition = inSession(
                "a", {spins, rule(RuleType::Event, Comparison::Ge, 10, "ramps"), balloon});
        CHECK(unlockProximity(definition, {{0, {90, false}}, {1, {9, false}}, {2, {1, true}}})
                      .imminent);
        CHECK_FALSE(unlockProximity(definition, {{0, {90, false}}, {1, {5, false}}, {2, {1, true}}})
                            .imminent);
    }

    SECTION("A rule not judged yet scores 0")
    {
        const auto definition = inSession("a", {spins, balloon});
        CHECK_FALSE(unlockProximity(definition, {{1, {1, true}}, {0, {50, false}}}).imminent);
        CHECK_FALSE(unlockProximity(definition, {{1, {1, true}}}).imminent);
        CHECK(unlockProximity(definition, {{0, {100, true}}})
                      .imminent); // the mode is all that's left
        CHECK(unlockProximity(definition, {}).score == Catch::Approx(0.0));
    }
}

TEST_CASE("Siblings met in different activations are not near a MODE_ACTIVATION unlock",
          "[achievements]")
{
    const auto definition = inSession("game-jackpots-in-one",
                                      {rule(RuleType::Event, Comparison::Ge, 3, "jackpot"),
                                       rule(RuleType::Mode, Comparison::Ge, 1, "x"),
                                       rule(RuleType::ModeActivation, Comparison::Ge, 1, "mb")});

    // Three jackpots in one multiball, x in another: each sibling's best, but no activation yet
    const auto proximity =
            unlockProximity(definition, {{0, {3, true}}, {1, {1, true}}, {2, {0, false}}});
    CHECK(proximity.score == Catch::Approx(0.0)); // as far along as its activations
    CHECK_FALSE(proximity.imminent);
}

TEST_CASE("Activations already counted don't bring the next one near", "[achievements]")
{
    const auto definition = inSession("game-five-multiballs",
                                      {rule(RuleType::Event, Comparison::Ge, 3, "jackpot"),
                                       rule(RuleType::ModeActivation, Comparison::Ge, 5, "mb")});

    // Four of five counted: 0.8 of the target, yet the fifth still needs all its jackpots
    const auto proximity = unlockProximity(definition, {{0, {3, true}}, {1, {4, false}}});
    CHECK(proximity.score == Catch::Approx(0.8)); // four of five activations, not the siblings
    CHECK_FALSE(proximity.imminent);
}
