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

#include <scorbit_sdk/self_update_c.h>
#include "utils/app_bundle.h"

using scorbit::detail::SwapRefusal;
static_assert(static_cast<int>(SwapRefusal::None) == SB_SELF_UPDATE_NOT_REFUSED);
static_assert(static_cast<int>(SwapRefusal::Translocated) == SB_SELF_UPDATE_TRANSLOCATED);
static_assert(static_cast<int>(SwapRefusal::FolderNotWritable)
              == SB_SELF_UPDATE_FOLDER_NOT_WRITABLE);
static_assert(static_cast<int>(SwapRefusal::VolumeCantSwap) == SB_SELF_UPDATE_VOLUME_CANT_SWAP);
static_assert(static_cast<int>(SwapRefusal::VolumeUnreadable) == SB_SELF_UPDATE_VOLUME_UNREADABLE);

bool sb_self_update_in_progress(const char *executable_path)
{
    if (!executable_path || !*executable_path) {
        return false;
    }
    try {
        return scorbit::detail::selfUpdateInProgress(executable_path);
    } catch (...) {
        return false;
    }
}

sb_self_update_refusal_t sb_self_update_refusal(const char *executable_path)
{
    if (!executable_path || !*executable_path) {
        return SB_SELF_UPDATE_NOT_REFUSED;
    }
    try {
        return static_cast<sb_self_update_refusal_t>(
                scorbit::detail::selfUpdateRefusal(executable_path));
    } catch (...) {
        return SB_SELF_UPDATE_NOT_REFUSED;
    }
}

bool sb_self_update_blocked(const char *executable_path)
{
    if (!executable_path || !*executable_path) {
        return false;
    }
    try {
        const auto bundle = scorbit::detail::enclosingAppBundle(executable_path);
        return bundle && scorbit::detail::isSelfUpdateDirKept(*bundle);
    } catch (...) {
        return false;
    }
}
