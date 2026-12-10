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

#pragma once

#include <scorbit_sdk/export.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Reports whether the program at @p executable_path is replacing its own macOS application
 * bundle with a newer one.
 *
 * A program that runs from `<name>.app/Contents/MacOS/` updates itself by swapping in the whole
 * bundle. From before the swap until that process exits, it holds a lock next to the bundle; this
 * reports whether a live process holds it. A lock left by a process that died is not held, so
 * this never stays `true` after a crash.
 *
 * Read-only and safe to call from any process, e.g. one answering a status query. Returns `false`
 * for a path that isn't inside an application bundle, and on Windows.
 *
 * @param executable_path The program's path as it was started, inside its bundle.
 */
SCORBIT_SDK_EXPORT
bool sb_self_update_in_progress(const char *executable_path);

/**
 * @brief Reports whether the program at @p executable_path can no longer update itself because a
 * bundle swap could not be undone.
 *
 * For the length of a swap, `<directory of the .app>/.scorbit-selfupdate/` is marked kept (an
 * `original-kept` file in it), and this reads `true`. Read this first, then
 * sb_self_update_in_progress(): updates are blocked only if this is `true` and that is `false`.
 * In that order a swap starting between the two reads can't look blocked, because the marker is
 * only written while the lock is held, and the lock is only released with the marker gone or
 * when its process exits. The marker is cleared once the swap is confirmed or undone. If it can't
 * be (the swapped-in bundle fails its check and swapping back fails too), or the process dies
 * mid-swap, the marker stays and no update runs. The next start
 * clears it if the bundle in place passes a check against the signature requirement recorded
 * before the swap. Otherwise it stays `true` across restarts until whoever repairs the bundle (an
 * installer replacing the app) removes the whole `.scorbit-selfupdate` directory; the SDK never
 * removes a kept one.
 *
 * Read-only and safe to call from any process. Returns `false` for a path that isn't inside an
 * application bundle, and on Windows.
 *
 * @param executable_path The program's path as it was started, inside its bundle.
 */
SCORBIT_SDK_EXPORT
bool sb_self_update_blocked(const char *executable_path);

/// Why a program's macOS application bundle can't be updated where it is.
typedef enum {
    SB_SELF_UPDATE_NOT_REFUSED = 0,         // nothing stops an update
    SB_SELF_UPDATE_TRANSLOCATED = 1,        // runs from a translocated (quarantined) copy
    SB_SELF_UPDATE_FOLDER_NOT_WRITABLE = 2, // the folder holding the bundle can't be written
    SB_SELF_UPDATE_VOLUME_CANT_SWAP = 3,    // its volume can't swap two names in one step
    SB_SELF_UPDATE_VOLUME_UNREADABLE = 4,   // its volume's capabilities can't be read
} sb_self_update_refusal_t;

/**
 * @brief Reports why the program at @p executable_path can't update its macOS application bundle
 * where it is.
 *
 * The updater makes the same check before downloading, and skips the update while it fails. It is
 * a property of the install, reported whether or not an update is offered, and it clears itself
 * once the cause is fixed. It doesn't cover an update in progress or blocked (see
 * sb_self_update_in_progress() and sb_self_update_blocked()), nor an unsigned program.
 * Writability is checked as the user of the process calling this, not the user the updating
 * program runs as: call it as that same user.
 *
 * Read-only and safe to call from any process. macOS application bundles only: returns
 * SB_SELF_UPDATE_NOT_REFUSED for a path that isn't inside one, on Windows, where the updater
 * refuses nothing before downloading, and on Linux, where its check is a remount that only the
 * updating process can try.
 *
 * @param executable_path The program's path as it was started, inside its bundle.
 */
SCORBIT_SDK_EXPORT
sb_self_update_refusal_t sb_self_update_refusal(const char *executable_path);

#ifdef __cplusplus
}
#endif
