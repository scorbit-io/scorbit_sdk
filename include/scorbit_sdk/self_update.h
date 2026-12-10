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

#include "self_update_c.h"

#include <string>

namespace scorbit {

/// @copydoc sb_self_update_in_progress
inline bool selfUpdateInProgress(const std::string &executablePath)
{
    return sb_self_update_in_progress(executablePath.c_str());
}

/// @copydoc sb_self_update_blocked
inline bool selfUpdateBlocked(const std::string &executablePath)
{
    return sb_self_update_blocked(executablePath.c_str());
}

/// @copydoc sb_self_update_refusal_t
enum class SelfUpdateRefusal {
    NotRefused = SB_SELF_UPDATE_NOT_REFUSED,
    Translocated = SB_SELF_UPDATE_TRANSLOCATED,
    FolderNotWritable = SB_SELF_UPDATE_FOLDER_NOT_WRITABLE,
    VolumeCantSwap = SB_SELF_UPDATE_VOLUME_CANT_SWAP,
    VolumeUnreadable = SB_SELF_UPDATE_VOLUME_UNREADABLE,
};

/// @copydoc sb_self_update_refusal
inline SelfUpdateRefusal selfUpdateRefusal(const std::string &executablePath)
{
    return static_cast<SelfUpdateRefusal>(sb_self_update_refusal(executablePath.c_str()));
}

} // namespace scorbit
