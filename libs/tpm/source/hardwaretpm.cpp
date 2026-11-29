/****************************************************************************
 *
 * @author Dilshod Mukhtarov <dilshodm(at)gmail.com>
 * Jun 2020
 *
 ****************************************************************************/

#include "tpm/hardwaretpm.h"
#include "atca_retry.h"
#include "tpm_identity.h"
#include "tpm_locate.h"

#include <logger/logger.h>

#include <algorithm>
#include <utility>

using ByteArray = utils::ByteArray;

HardwareTpm::HardwareTpm(TpmBusFlags busFlags, const std::string &usbDevicePath,
                         UsbLocator locateUsb)
    : m_busFlags(busFlags)
    , m_usbDevicePath(usbDevicePath)
    , m_locateUsb(std::move(locateUsb))
{
    readIdentity();
    m_identityRead = true;
}

HardwareTpm::~HardwareTpm()
{
}

bool HardwareTpm::hasTpm() const
{
    return tpm().ok();
}

bool HardwareTpm::busy() const
{
    const std::lock_guard<std::mutex> lock {m_deviceMutex};
    return m_busy;
}

bool HardwareTpm::isValid() const
{
    auto serialNumber = serial();
    if (serialNumber < 15004)
        return false;

    int sum = 0;
    while (serialNumber != 0) {
        sum += serialNumber % 10;
        serialNumber /= 10;
    }

    return sum % 10 == 0 && m_uuid.size() == 16;
}

std::string HardwareTpm::provider() const
{
    return HW_PROVIDER;
}

uint64_t HardwareTpm::serial() const
{
    return m_serial;
}

std::string HardwareTpm::uuid() const
{
    return m_uuid.hex();
}

std::string HardwareTpm::signMessage(const ByteArray &message) const
{
    auto device = tpm();
    if (!device.ok()) {
        return {};
    }

    auto signature = device.signMessage(KEY4_SLOT, message);
    noteSignBusy(device);
    return signature.hex();
}

// The open may succeed and the sign itself still time out on the tap pad lock; record that too,
// so a busy signature is reported as busy rather than as a failed signer.
void HardwareTpm::noteSignBusy(const Tpm &device) const
{
    const std::lock_guard<std::mutex> lock {m_deviceMutex};
    m_busy = device.busy();
}

ByteArray HardwareTpm::signDigest(const ByteArray &digest) const
{
    auto device = tpm();
    if (!device.ok()) {
        // Issuing the command anyway would hand calib_sign a null ATCADevice,
        // which comes back as ATCA_BAD_PARAM -- an error about our own call,
        // not about the chip, and useless to report as a signing failure.
        return {};
    }

    auto signature = device.signDigest(KEY4_SLOT, digest);
    noteSignBusy(device);
    return signature;
}

// A busy pad is skipped, never waited for: callers send no key and ask again later. Leaves
// m_busy alone, which describes the signer's last attempt and steers its auth deferral.
std::optional<ByteArray> HardwareTpm::publicKey(int slot) const
{
    constexpr int MAX_SLOT = 15;            // ATECC508A data slots 0..15
    constexpr size_t P256_PUBKEY_SIZE = 64; // X || Y
    if (slot < 0 || slot > MAX_SLOT) {
        return std::nullopt;
    }

    // A signer mid-open holds this; waiting for it would be waiting for the pad.
    std::unique_lock<std::mutex> lock {m_deviceMutex, std::try_to_lock};
    if (!lock.owns_lock() || !m_device.isValid()) {
        return std::nullopt;
    }

    const atca_retry::NoLockWaitScope noWait;
    // Exact route: a failed open keeps the route and scans nothing; rediscovery is the signer's.
    Tpm device {m_device,
                [this](uint64_t serial, const ByteArray &uuid) { return isOurChip(serial, uuid); },
                true};
    lock.unlock();
    if (!device.ok()) {
        if (device.busy()) {
            INF("Slot {} public key not read: tap pad busy", slot);
        }
        return std::nullopt;
    }

    auto key = device.getPublicKey(static_cast<uint16_t>(slot));
    if (device.busy()) {
        INF("Slot {} public key not read: tap pad busy", slot);
    }
    const bool allZero = std::all_of(key.cbegin(), key.cend(), [](auto b) { return b == 0; });
    if (key.size() != P256_PUBKEY_SIZE || allZero) {
        return std::nullopt;
    }
    return key;
}

/**
 * @brief Open the TPM, rediscovering it if the cached location went stale.
 *
 * The cached TpmDevice is only a hint. A probe that resets re-enumerates on
 * USB, and the ttyACM node it comes back on need not be the one it left: a
 * Spike2 in the field moved its TPM from /dev/ttyACM1 to /dev/ttyACM2 after a
 * probe watchdog reset, and because the cache was written once at construction
 * and never revisited, every signature failed for three hours until scorbitd
 * was restarted. Worse, the stale node by then belonged to the NFC endpoint,
 * so each attempt was poking an unrelated device.
 *
 * So a cached location that stops working is dropped rather than retried
 * forever, and the next call falls back to full discovery. On success the
 * cache is refreshed so the recovery costs one failed open, not one per
 * signature.
 *
 * Tpm's own libusb CDC scan cannot follow the move on a host with cdc-acm,
 * which owns those interfaces (every Spike2), so when discovery fails the
 * locator is asked where the chip answers now and that node is tried. On 22727
 * a replugged tap pad came back with the TPM on ttyACM2 and ttyACM1 reused by
 * the NFC port, and without this only a restart recovered it (SB-4407).
 *
 * m_usbDevicePath survives the drop on purpose. It stays the first thing
 * discovery tries, which is all a platform without the libusb CDC scan has to
 * go on, and a USB discovery overwrites it with wherever the chip actually
 * turned up. Finding the chip on I2C leaves it alone rather than blanking it,
 * so a board with both still has a USB hint to fall back to.
 */
Tpm HardwareTpm::tpm() const
{
    const std::lock_guard<std::mutex> lock {m_deviceMutex};
    const auto accept = [this](uint64_t serial, const ByteArray &uuid) {
        return isOurChip(serial, uuid);
    };

    if (m_device.isValid()) {
        Tpm cached {m_device, accept};
        m_busy = !cached.ok() && cached.busy();
        if (cached.ok()) {
            remember(cached.device());
            return cached;
        }
        // Another process holds the tap pad: the chip has not gone anywhere, so keep the route,
        // and do not rediscover, which would write probes into the holder's sequence.
        if (m_busy) {
            WRN("HSM busy (tap pad held by another process), will retry later");
            return cached;
        }

        WRN("Cached HSM device is no longer reachable, rediscovering...");
        m_device = {};
    }

    Tpm discovered {m_busFlags, m_usbDevicePath, accept};
    m_busy = !discovered.ok() && discovered.busy();
    if (m_busy) {
        WRN("HSM busy (tap pad held by another process), will retry later");
        return discovered;
    }
    if (!discovered.ok() && m_busFlags.hasFlag(TpmBus::USB)) {
        bool locatorBusy = false;
        if (const auto moved = tpm_locate::movedPath(m_usbDevicePath, m_locateUsb, &locatorBusy);
            !moved.empty()) {
            INF("TPM CDC port moved from {} to {}", m_usbDevicePath, moved);
            discovered = Tpm {TpmBus::USB, moved, accept};
            m_busy = !discovered.ok() && discovered.busy();
        } else if (locatorBusy) {
            WRN("HSM busy (tap pad held by another process), will retry later");
            m_busy = true;
        }
    }
    if (discovered.ok()) {
        remember(discovered.device());
    }
    return discovered;
}

// The open may have found the chip somewhere other than the path it was given.
void HardwareTpm::remember(const TpmDevice &device) const
{
    m_device = device;
    if (device.bus == TpmBus::USB) {
        m_usbDevicePath = device.usbDevicePath;
    }
}

// Any chip will do while the constructor reads the identity; after that only this one will.
bool HardwareTpm::isOurChip(uint64_t serial, const ByteArray &uuid) const
{
    return !m_identityRead || tpm_identity::isSameChip(m_serial, m_uuid, serial, uuid);
}

bool HardwareTpm::readIdentity()
{
    auto tpm1 = tpm();
    if (!tpm1.ok() || !tpm1.readIdentity()) {
        m_serial = 0;
        m_uuid.clear();

        // A chip we cannot read an identity out of is not one worth caching a
        // route to, even if opening it happened to succeed -- unless the read
        // only failed because the tap pad was busy, which says nothing about it.
        const std::lock_guard<std::mutex> lock {m_deviceMutex};
        // tpm() already set m_busy for this attempt (e.g. a busy locator); only add to it.
        m_busy = m_busy || tpm1.busy();
        if (!m_busy) {
            m_device = {};
        }
        return false;
    }

    m_serial = tpm1.serialNumber();
    m_uuid = tpm1.uuid();
    // tpm() has already cached the location this was reached on.
    return true;
}
