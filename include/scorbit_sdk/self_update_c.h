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
 * If the swapped-in bundle fails its check and swapping the original back fails too, the original
 * bundle is left at `<directory of the .app>/.scorbit-selfupdate/new/<name>.app`. That directory is
 * then kept, marked by an `original-kept` file in it: the SDK never removes it, and runs no update
 * while it is there. Whoever repairs the bundle (an installer replacing the app, or a person moving
 * the original back) must also remove the whole `.scorbit-selfupdate` directory. This is `true`
 * while the marker exists, whatever the lock state, across restarts.
 *
 * Read-only and safe to call from any process. Returns `false` for a path that isn't inside an
 * application bundle, and on Windows.
 *
 * @param executable_path The program's path as it was started, inside its bundle.
 */
SCORBIT_SDK_EXPORT
bool sb_self_update_blocked(const char *executable_path);

#ifdef __cplusplus
}
#endif
