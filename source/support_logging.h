/*
 * Scorbit SDK
 *
 * (c) 2026 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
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

#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <limits>
#include <optional>

namespace scorbit {
namespace detail {

/// Whether support has turned full logging on for this device, and until when.
struct SupportLogging {
    bool enabled {false};
    std::int64_t until {0}; ///< Wall-clock Unix seconds; 0 when off
};

/// Reads a support-logging `until` as the api sends it: Unix seconds when on, null when off. An
/// `until` at or before @p nowS is off too. nullopt for anything else, which changes nothing.
inline auto parseSupportLogging(const nlohmann::json &until, std::int64_t nowS)
        -> std::optional<SupportLogging>
{
    if (until.is_null()) {
        return SupportLogging {};
    }
    // An unsigned value past int64 would wrap negative and read as off
    if (!until.is_number_integer()
        || (until.is_number_unsigned()
            && until.get<std::uint64_t>()
                       > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) {
        return std::nullopt;
    }
    const auto value = until.get<std::int64_t>();
    if (value <= nowS) {
        return SupportLogging {};
    }
    return SupportLogging {true, value};
}

} // namespace detail
} // namespace scorbit
