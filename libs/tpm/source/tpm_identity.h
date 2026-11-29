/****************************************************************************
 *
 * Sep 2026
 *
 ****************************************************************************/

#pragma once

#include <utils/bytearray.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace tpm_identity {

/**
 * @brief Whether a chip that opened is the one this device was provisioned with.
 *
 * A reused ttyACM node or a fallback discovery can open another TPM, such as
 * the NFC probe's (SB-4407). An unknown expected identity matches nothing.
 */
inline bool isSameChip(uint64_t expectedSerial, const utils::ByteArray &expectedUuid,
                       uint64_t serial, const utils::ByteArray &uuid)
{
    return !expectedUuid.empty() && serial == expectedSerial && uuid == expectedUuid;
}

/// What a slot read must hand back to be a key: P-256 X || Y, never the zero-filled buffer a
/// failed read leaves behind.
inline bool isUsablePublicKey(const utils::ByteArray &key)
{
    constexpr size_t P256_PUBKEY_SIZE = 64;
    return key.size() == P256_PUBKEY_SIZE
        && std::any_of(key.cbegin(), key.cend(), [](uint8_t b) { return b != 0; });
}

} // namespace tpm_identity
