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

#include <algorithm>
#include <chrono>
#include <deque>
#include <optional>
#include <string>

namespace scorbit {
namespace detail {
namespace competitions {

/** Which device message, and so which endpoint. */
enum class MessageKind {
    GoalInstalled,
    AttemptStarted,
    AttemptReleased,
    AttemptInterrupted,
    Qualification,
    GameOver,
    AttemptHeartbeat,
    AttemptUnknown,
};

/** A message for the API, rendered once from the saved record and sent unchanged every time. */
struct OutgoingMessage {
    std::string attempt;
    MessageKind kind {MessageKind::GoalInstalled};
    std::string body;
    /** The control an `attempt_released` or `attempt_unknown` answers; empty for the others. */
    std::string control {};
    /** The report id of a `qualification`; empty for the other kinds. */
    std::string report {};

    bool operator==(const OutgoingMessage &) const = default;
};

/**
 * The competition messages waiting for the API's answer, as a passive state machine, like
 * achievements::ReportOutbox: the owner sends what @ref next returns and reports how it went.
 *
 * - One message is in flight at a time, in the order queued: an attempt's install goes before its
 *   start.
 * - A message is resent unchanged until the server answers it: a receipt, or a refusal, which is
 *   final. A failure backs off from @ref INITIAL_BACKOFF, doubling up to @ref MAX_BACKOFF, and
 *   sends the message, with the rest of its attempt, behind the other attempts' messages.
 */
class MessageOutbox
{
public:
    static constexpr std::chrono::milliseconds INITIAL_BACKOFF {1000};
    static constexpr std::chrono::milliseconds MAX_BACKOFF {30000};

    /** Queues @p message, unless the same one is already queued or in flight. */
    void add(OutgoingMessage message);

    /**
     * Queues @p message ahead of every other, unless it is in flight: a release's answer the
     * server waits for before it takes the attempt's start (`release_pending`).
     */
    void addFirst(OutgoingMessage message);

    /**
     * Queues heartbeat @p message in place of any of its attempt's still queued: only the latest
     * is worth sending.
     */
    void addHeartbeat(OutgoingMessage message)
    {
        dropHeartbeats(message.attempt);
        m_queue.push_back(std::move(message));
    }

    /** Forgets the queued heartbeats of @p attempt. */
    void dropHeartbeats(const std::string &attempt)
    {
        std::erase_if(m_queue, [&](const OutgoingMessage &m) {
            return m.kind == MessageKind::AttemptHeartbeat && m.attempt == attempt;
        });
    }

    /** Drops a queued game over of @p attempt, whose start the server will never have. */
    void dropGameOver(const std::string &attempt)
    {
        std::erase_if(m_queue, [&](const OutgoingMessage &m) {
            return m.kind == MessageKind::GameOver && m.attempt == attempt;
        });
    }

    /**
     * Lets the in-flight message go whatever its answer, without resetting the backoff: a
     * heartbeat is never resent, and must not shorten another message's backoff.
     */
    void letGo() { m_inFlight.reset(); }

    /** The next message to send, marked in flight; nullopt if nothing can be sent now. */
    std::optional<OutgoingMessage> next();

    /** The server answered the in-flight message: saved, duplicate, or refused for good. */
    void answered();

    /**
     * Forgets every queued install and start of @p attempt, one the server refused or the device
     * dropped. An answer to a release is kept: the server waits for it whatever became of the
     * attempt. So is a qualification report, which a release may keep: @ref dropReport forgets it.
     */
    void drop(const std::string &attempt)
    {
        std::erase_if(m_queue, [&](const OutgoingMessage &m) {
            return m.attempt == attempt
                && (m.kind == MessageKind::GoalInstalled || m.kind == MessageKind::AttemptStarted);
        });
    }

    /** Drops a queued interruption when its attempt or named qualification can't count. */
    void dropInterruption(const std::string &attempt)
    {
        std::erase_if(m_queue, [&](const OutgoingMessage &m) {
            return m.kind == MessageKind::AttemptInterrupted && m.attempt == attempt;
        });
    }

    /** Forgets qualification report @p report, if queued. One in flight is let go on its answer. */
    void dropReport(const std::string &report)
    {
        std::erase_if(m_queue, [&](const OutgoingMessage &m) {
            return m.kind == MessageKind::Qualification && m.report == report;
        });
    }

    /**
     * The in-flight message got no answer. It goes to the back of the queue, its attempt's other
     * messages after it in order; the owner waits for the returned delay, then calls
     * @ref retryReady.
     */
    std::chrono::milliseconds failed();

    /** The backoff delay returned by @ref failed has elapsed. */
    void retryReady() { m_backingOff = false; }

    /** Whether the answer to release @p control is queued or in flight. */
    bool holdsRelease(const std::string &control) const
    {
        auto answers = [&](const OutgoingMessage &m) {
            return m.kind == MessageKind::AttemptReleased && m.control == control;
        };
        return (m_inFlight && answers(*m_inFlight)) || std::ranges::any_of(m_queue, answers);
    }

    bool hasInFlight() const { return m_inFlight.has_value(); }
    bool empty() const { return m_queue.empty() && !m_inFlight; }

private:
    std::deque<OutgoingMessage> m_queue;
    std::optional<OutgoingMessage> m_inFlight;
    bool m_backingOff {false};
    std::chrono::milliseconds m_backoff {INITIAL_BACKOFF};
};

} // namespace competitions
} // namespace detail
} // namespace scorbit
