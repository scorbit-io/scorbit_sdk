#include <catch2/catch_test_macros.hpp>

#include "tpm_identity.h"

using tpm_identity::isSameChip;
using utils::ByteArray;

namespace {
const ByteArray OURS {0x01, 0x02, 0x03, 0x04};
const ByteArray OTHER {0x09, 0x08, 0x07, 0x06};
} // namespace

TEST_CASE("the provisioned chip is recognised", "[tpm_identity]")
{
    CHECK(isSameChip(20558, OURS, 20558, OURS));
}

TEST_CASE("a chip with another uuid is refused", "[tpm_identity]")
{
    CHECK_FALSE(isSameChip(20558, OURS, 20558, OTHER));
}

TEST_CASE("a chip with another serial is refused", "[tpm_identity]")
{
    CHECK_FALSE(isSameChip(20558, OURS, 31871, OURS));
}

TEST_CASE("a chip that reports no identity is refused once ours is known", "[tpm_identity]")
{
    CHECK_FALSE(isSameChip(20558, OURS, 0, ByteArray {}));
}

TEST_CASE("an unknown expected identity matches no chip", "[tpm_identity]")
{
    CHECK_FALSE(isSameChip(0, ByteArray {}, 20558, OURS));
    CHECK_FALSE(isSameChip(0, ByteArray {}, 0, ByteArray {}));
}

TEST_CASE("a slot read is a key only as 64 bytes that are not all zero", "[tpm_identity]")
{
    using tpm_identity::isUsablePublicKey;

    ByteArray key(64, 0);
    for (size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<uint8_t>(i + 1);
    }
    CHECK(isUsablePublicKey(key));
    ByteArray lastByteOnly(64, 0);
    lastByteOnly[63] = 0x01;
    CHECK(isUsablePublicKey(lastByteOnly));

    // What a failed read leaves: the zero-filled buffer, or nothing at all.
    CHECK_FALSE(isUsablePublicKey(ByteArray(64, 0)));
    CHECK_FALSE(isUsablePublicKey(ByteArray {}));
    // An uncompressed point with its 0x04 prefix, or a truncated one, is not X || Y.
    CHECK_FALSE(isUsablePublicKey(ByteArray(65, 0x04)));
    CHECK_FALSE(isUsablePublicKey(ByteArray(63, 0x01)));
}
