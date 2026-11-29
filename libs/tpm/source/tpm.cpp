/****************************************************************************
 *
 * @author Dilshod Mukhtarov <dilshodm(at)gmail.com>
 * Jun 2020
 *
 ****************************************************************************/

#include "tpm/tpm.h"
#include "atca_retry.h"
#include "tpm/tappad_lock.h"

#include <logger/logger.h>
#include <cryptoauthlib.h>
#include <atca_device.h>
#include <host/atca_host.h>
#if defined(__linux__) && defined(ATCA_HAL_KIT_UART_LIBUSB)
#    include <hal/hal_linux_cdc_libusb.h>
#endif
#include <assert.h>
#include <cstring>
#include <functional>

constexpr uint8_t SLB_I2C_BUS = 1;
constexpr uint8_t SCORBITRON_V1_I2C_BUS = 0;

using atca_retry::atcaRetry;

namespace {

// Opening a kit-protocol device writes a probe to it (kit_init's board:device), so for a tap pad it
// is a chip sequence like any other and must not interleave with another process's. An I2C chip is
// not on the tap pad and never waits for its lock.
ATCA_STATUS initDevice(ATCADevice *device, ATCAIfaceCfg *config, bool tappad)
{
    if (!tappad) {
        return atcab_init_ext(device, config);
    }
    const TappadLock hold {atca_retry::holdTimeoutMs()};
    if (!hold.ok()) {
        WRN("atcab_init_ext: tap pad busy, not opening the device this time");
        return hold.status();
    }
    return atcab_init_ext(device, config);
}

} // namespace

struct Tpm::Impl {
    Impl()
        : uuid(16, 0)
    {
        assert(uuid.size() == 16);
    }

    ~Impl()
    {
        if (atcaDevice) {
            atcab_release_ext(&atcaDevice);
        }
    }

    ATCAIfaceCfg atcaConfig;
    ATCADevice atcaDevice {nullptr};

    std::string usbDevicePath;

    ByteArray infoResult;
    ByteArray uuid;
    uint64_t serialNumber {0};
    TpmDevice device;
    TpmChipFilter accept;

    bool tappad {false}; // the chip is on a tap pad (kit protocol over CDC or HID), not on I2C
    bool busy {false};   // an open or a call gave up because the tap pad lock was held
    int usbRoutesTried {0}; // CDC paths and HID attempts this open made (read by tests)
};

int TpmTestAccess::usbRoutesTried(const Tpm &tpm)
{
    return tpm.p->usbRoutesTried;
}

/********************************************************************
 * Tpm class
 ********************************************************************/

Tpm::Tpm(TpmBusFlags busFlags, const std::string &usbDevicePath, TpmChipFilter accept)
    : p {std::make_unique<Impl>()}
{
    p->accept = std::move(accept);
    bool found = false;

    // 1- Try to use the local I2C TPM
    if (!found && busFlags.hasFlag(TpmBus::I2C)) {
        found = tryI2cBus(p.get(), SLB_I2C_BUS);
        if (!found) {
            found = tryI2cBus(p.get(), SCORBITRON_V1_I2C_BUS);
        }
    }

    // 2- Try to use the TPM on the Scorbit probe (USB CDC or HID)
    if (!found && busFlags.hasFlag(TpmBus::USB)) {
        found = tryUsbBus(p.get(), usbDevicePath);
    }

    if (found) {
        INF("TPM found!");
        readIdentity();
    } else {
        WRN("Coudn't initialize HSM device");
    }
}

Tpm::Tpm(const TpmDevice &device, TpmChipFilter accept, bool exactRoute)
    : p {std::make_unique<Impl>()}
{
    p->accept = std::move(accept);
    // An empty device is how HardwareTpm says "no usable chip"; nothing to open.
    if (!device.isValid()) {
        return;
    }

    bool found = false;

    if (device.bus == TpmBus::I2C) {
        found = tryI2cBus(p.get(), device.i2cBus, true);
    } else if (device.bus == TpmBus::USB) {
        found = tryUsbBus(p.get(), device.usbDevicePath, true, exactRoute);
    }

    if (found) {
        INF("TPM found!");
        readIdentity();
    } else {
        WRN("Coudn't initialize cached HSM device");
    }
}

Tpm::Tpm(Tpm &&other) noexcept = default;

Tpm &Tpm::operator=(Tpm &&other) noexcept = default;

Tpm::~Tpm()
{
}

bool Tpm::ok() const
{
    return !p->infoResult.empty();
}

bool Tpm::busy() const
{
    return p->busy;
}

int Tpm::retry(const std::function<int()> &func)
{
    const auto status = atcaRetry(func, p->tappad);
    if (status == TappadLock::BUSY) {
        p->busy = true;
    }
    return status;
}

TpmDevice Tpm::device() const
{
    return p->device;
}

ByteArray Tpm::info()
{
    if (!p->infoResult.empty())
        return p->infoResult;

    ByteArray result(INFO_SIZE, 0);
    auto status = retry(std::bind(calib_info, p->atcaDevice, result.data()));
    if (status != ATCA_SUCCESS) {
        if (status != ATCA_COMM_FAIL) {
            ERR("{}: error {}", __func__, static_cast<int>(status));
        }
        return ByteArray();
    }

    return result;
}

ByteArray Tpm::tpmSerialNumber()
{
    ByteArray result(ATCA_SERIAL_NUM_SIZE, 0);
    auto status = retry(std::bind(calib_read_serial_number, p->atcaDevice, result.data()));
    if (status != ATCA_SUCCESS) {
        ERR("{}: error {}", __func__, static_cast<int>(status));
        return ByteArray();
    }

    return result;
}

uint64_t Tpm::serialNumber() const
{
    return p->serialNumber;
}

ByteArray Tpm::uuid() const
{
    return p->uuid;
}

bool Tpm::readSerialUuid()
{
    ByteArray data(ATCA_BLOCK_SIZE, 0);
    auto status = retry(std::bind(calib_read_bytes_zone, p->atcaDevice, ATCA_ZONE_DATA, SERIAL_SLOT,
                                  0, data.data(), ATCA_BLOCK_SIZE));
    if (status != ATCA_SUCCESS) {
        ERR("{}: slot {}, error {}", __func__, SERIAL_SLOT, static_cast<int>(status));
        return false;
    }

    std::memcpy(&p->serialNumber, data.data(), sizeof(p->serialNumber));
    auto it = data.cbegin() + sizeof(p->serialNumber);
    for (auto &a : p->uuid) {
        a = *it++;
    }

    return true;
}

bool Tpm::readIdentity()
{
    if (ok() && isDataLocked()) {
        return readSerialUuid();
    }

    return false;
}

bool Tpm::isConfigLocked()
{
    bool isLocked = false;
    auto status = retry(std::bind(calib_is_locked, p->atcaDevice, LOCK_ZONE_CONFIG, &isLocked));
    if (status != ATCA_SUCCESS) {
        ERR("{}: error {}", __func__, static_cast<int>(status));
    }

    return isLocked;
}

bool Tpm::isDataLocked()
{
    bool isLocked = false;
    auto status = retry(std::bind(calib_is_locked, p->atcaDevice, LOCK_ZONE_DATA, &isLocked));
    if (status != ATCA_SUCCESS) {
        ERR("{}: error {}", __func__, static_cast<int>(status));
    }

    return isLocked;
}

ByteArray Tpm::readConfig()
{
    ByteArray config(ATCA_ECC_CONFIG_SIZE, 0);
    auto status = retry(std::bind(calib_read_config_zone, p->atcaDevice, config.data()));
    if (status != ATCA_SUCCESS) {
        ERR("{}: error {}", __func__, static_cast<int>(status));
        return ByteArray();
    }

    return config;
}

bool Tpm::verifySignature(const ByteArray &message, const ByteArray &signature,
                          const ByteArray &publicKey)
{
    ByteArray digest(ATCA_SHA256_DIGEST_SIZE, 0);
    atcah_sha256(message.size(), message.data(), digest.data());

    bool isVerified;
    auto status = retry(std::bind(calib_verify_extern, p->atcaDevice, digest.data(),
                                  signature.data(), publicKey.data(), &isVerified));
    if (status != ATCA_SUCCESS) {
        ERR("{}: error {}", __func__, static_cast<int>(status));
        return false;
    }

    return isVerified;
}

ByteArray Tpm::signMessage(uint16_t keyId, const ByteArray &message)
{
    ByteArray digest(ATCA_SHA256_DIGEST_SIZE, 0);
    atcah_sha256(message.size(), message.data(), digest.data());

    return signDigest(keyId, digest);
}

ByteArray Tpm::signDigest(uint16_t keyId, const ByteArray &digest)
{
    ByteArray signature(ATCA_ECCP256_SIG_SIZE, 0);
    auto status =
            retry(std::bind(calib_sign, p->atcaDevice, keyId, digest.data(), signature.data()));
    if (status != ATCA_SUCCESS) {
        // Busy is expected contention, already warned about by the retry; the caller escalates
        // a long deferral itself (README-tappad-lock.md).
        if (status != TappadLock::BUSY) {
            ERR("{}: error {}", __func__, static_cast<int>(status));
        }
        return ByteArray();
    }

    return signature;
}

ByteArray Tpm::getPublicKey(uint16_t keyId)
{
    ByteArray data(ATCA_ECCP256_PUBKEY_SIZE, 0);
    auto status = retry(std::bind(calib_get_pubkey, p->atcaDevice, keyId, data.data()));
    if (status != ATCA_SUCCESS) {
        // Busy is expected contention, already warned about by the retry.
        if (status != TappadLock::BUSY) {
            ERR("{}: error {}", __func__, static_cast<int>(status));
        }
        return ByteArray();
    }

    return data;
}

bool Tpm::writeConfig(const uint8_t ATECC508A_CONFIGDATA[])
{
    auto status = retry(std::bind(calib_write_config_zone, p->atcaDevice, ATECC508A_CONFIGDATA));
    if (status != ATCA_SUCCESS) {
        ERR("{}: couldn't write config, error {}", __func__, static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::lockConfig()
{
    auto status = retry(std::bind(calib_lock_config_zone, p->atcaDevice));
    if (status != ATCA_SUCCESS) {
        ERR("{}: couldn't lock config, error {}", __func__, static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::lockData()
{
    if (isDataLocked())
        return false;

    auto status = retry(std::bind(calib_lock_data_zone, p->atcaDevice));
    if (status != ATCA_SUCCESS) {
        ERR("{}: couldn't lock data zone, error {}", __func__, static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::writeKey(uint16_t keyId, const ByteArray &key)
{
    if (key.size() != 4 + ATCA_ECCP256_KEY_SIZE) {
        ERR("{}: wrong key size {} for slot {}", __func__, key.size(), keyId);
        return false;
    }

    auto status = retry(
            std::bind(calib_priv_write, p->atcaDevice, keyId, key.data(), 0, nullptr, nullptr));
    if (status != ATCA_SUCCESS) {
        ERR("{}: slot {}, error {}", __func__, keyId, static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::genKey(uint16_t keyId)
{
    auto status = retry(std::bind(calib_genkey, p->atcaDevice, keyId, nullptr));
    if (status != ATCA_SUCCESS) {
        ERR("{}: couldn't generate key on slot {}, error {}", __func__, keyId,
            static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::writeData(uint16_t slot, const ByteArray &data)
{
    if (data.size() == 0 || data.size() % ATCA_BLOCK_SIZE != 0) {
        ERR("{}: wrong data size {} for slot {}", __func__, data.size(), slot);
        return false;
    }

    auto status = retry(std::bind(calib_write_bytes_zone, p->atcaDevice, ATCA_ZONE_DATA, slot, 0,
                                  data.data(), data.size()));
    if (status != ATCA_SUCCESS) {
        ERR("{}: slot {}, error {}", __func__, slot, static_cast<int>(status));
        return false;
    }

    return true;
}

bool Tpm::tryI2cBus(Impl *p, uint8_t i2cBus, bool quiet)
{
    if (!quiet) {
        INF("Trying I2C TPM: on bus {}", i2cBus);
    }

    // Re-initialize the atcaDevice and atcaConfig
    if (p->atcaDevice) {
        atcab_release_ext(&p->atcaDevice);
    }
    p->atcaDevice = nullptr;
    p->atcaConfig = ATCAIfaceCfg();

    p->atcaConfig.iface_type = ATCA_I2C_IFACE;
    p->atcaConfig.devtype = ATECC508A;
    p->atcaConfig.atcai2c.address = I2C_ADDRESS;
    p->atcaConfig.atcai2c.bus = i2cBus;
    p->atcaConfig.atcai2c.baud = 100000;
    p->atcaConfig.wake_delay = 1500;
    p->atcaConfig.rx_retries = 20;

    p->tappad = false;
    if (initDevice(&p->atcaDevice, &p->atcaConfig, p->tappad) != ATCA_SUCCESS) {
        return false;
    }

    p->infoResult = info();
    if (ok() && !accepted(p)) {
        p->infoResult.clear();
        atcab_release_ext(&p->atcaDevice);
        p->atcaDevice = nullptr;
        return false;
    }
    if (ok()) {
        p->device = TpmDevice {TpmBus::I2C, i2cBus, {}};
    }
    return ok();
}

bool Tpm::accepted(Impl *p)
{
    if (!p->accept) {
        return true;
    }
    readIdentity();
    // An identity the tap pad lock kept us from reading says nothing about whose chip this is.
    if (p->busy) {
        return false;
    }
    if (p->accept(p->serialNumber, p->uuid)) {
        return true;
    }
    WRN("Skipping an HSM that is not this device's (serial {})", p->serialNumber);
    return false;
}

bool Tpm::tryUsbBus(Impl *p, const std::string &devicePath, bool quiet, bool exactPath)
{
    const auto releaseDevice = [p] {
        if (p->atcaDevice) {
            atcab_release_ext(&p->atcaDevice);
        }
        p->atcaDevice = nullptr;
        p->atcaConfig = ATCAIfaceCfg();
        p->infoResult.clear();
    };

    const auto initialize = [this, p, &releaseDevice](const std::string &path) {
        p->tappad = true;
        if (auto status = initDevice(&p->atcaDevice, &p->atcaConfig, p->tappad);
            status != ATCA_SUCCESS) {
            if (status == TappadLock::BUSY) {
                p->busy = true;
            } else if (status != ATCA_GEN_FAIL) {
                WRN("atca_init_ext failed: {}", static_cast<int>(status));
            }
            releaseDevice();
            return false;
        }

        p->infoResult = info();
        if (!ok() || !accepted(p)) {
            releaseDevice();
            return false;
        }

        p->device = TpmDevice {TpmBus::USB, 0, path};
        return true;
    };

    const auto tryCdc = [p, quiet, &releaseDevice, &initialize](const std::string &path) {
        releaseDevice();
        ++p->usbRoutesTried;
        if (!quiet) {
            INF("Trying USB CDC TPM at {}", path);
        }
        p->usbDevicePath = path;
        p->atcaConfig.iface_type = ATCA_UART_IFACE;
        p->atcaConfig.devtype = ATECC508A;
        p->atcaConfig.atcauart.dev_interface = ATCA_KIT_AUTO_IFACE;
        p->atcaConfig.atcauart.dev_identity = I2C_ADDRESS;
        p->atcaConfig.atcauart.baud = 115200;
        p->atcaConfig.atcauart.wordsize = 8;
        p->atcaConfig.atcauart.parity = 2; // none
        p->atcaConfig.atcauart.stopbits = 1;
        p->atcaConfig.cfg_data = const_cast<char *>(p->usbDevicePath.c_str());
        p->atcaConfig.wake_delay = 1500;
        p->atcaConfig.rx_retries = 20;
        return initialize(path);
    };

    const auto tryHid = [p, quiet, &releaseDevice, &initialize] {
        releaseDevice();
        ++p->usbRoutesTried;
        if (!quiet) {
            INF("Trying USB HID TPM");
        }
#ifdef DM320118
        p->atcaConfig.iface_type = ATCA_HID_IFACE;
        p->atcaConfig.devtype = ATECC608A;
        p->atcaConfig.atcahid.idx = 0;
        p->atcaConfig.atcahid.vid = 0x3eb;
        p->atcaConfig.atcahid.pid = 0x2312;
        p->atcaConfig.atcahid.packetsize = 64;
#else
        p->atcaConfig.iface_type = ATCA_HID_IFACE;
        p->atcaConfig.devtype = ATECC508A;
        p->atcaConfig.atcahid.idx = 0;
        p->atcaConfig.atcahid.vid = 0xCAFE;
        p->atcaConfig.atcahid.pid = 0x4005;
        p->atcaConfig.atcahid.packetsize = 64;
#endif
        p->atcaConfig.wake_delay = 1500;
        p->atcaConfig.rx_retries = 20;
        return initialize({});
    };

    // An exact route is the one transport it names: a CDC path, or HID, which is cached with none.
    if (exactPath) {
        if (devicePath.empty() ? tryHid() : tryCdc(devicePath)) {
            return true;
        }
        releaseDevice();
        return false;
    }

    // A discovered tty or cached synthetic path is always the first choice.
    if (!devicePath.empty() && tryCdc(devicePath)) {
        return true;
    }
    if (p->busy) {
        return false;
    }

    // Try CDC-capable devices found via libusb before falling back to HID.
#if defined(__linux__) && defined(ATCA_HAL_KIT_UART_LIBUSB)
    char paths[ATCA_CDC_LIBUSB_MAX_PATHS][ATCA_CDC_LIBUSB_PATH_SIZE] {};
    const auto pathCount = hal_cdc_libusb_find(paths, ATCA_CDC_LIBUSB_MAX_PATHS);
    for (size_t i = 0; i < pathCount; ++i) {
        if (devicePath != paths[i] && tryCdc(paths[i])) {
            return true;
        }
        if (p->busy) {
            return false;
        }
    }
#endif

    if (tryHid()) {
        return true;
    }

    releaseDevice();
    return false;
}
