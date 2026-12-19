#ifndef INOTIA4_BRIDGE_JNI_BRIDGE_CRYPTO_HASH_H_
#define INOTIA4_BRIDGE_JNI_BRIDGE_CRYPTO_HASH_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace inotia4::bridge::jni_bridge {

// Computes MD5, SHA-1, or SHA-256 digest bytes for `data[0..len)`.
// Algorithm matching is case-insensitive and accepts "MD5", "SHA-1"/"SHA1", "SHA-256"/"SHA256".
// Returns empty vector for unsupported algorithm names.
std::vector<uint8_t> ComputeHash(
    std::string_view algorithm,
    const uint8_t* data,
    size_t len);

// Computes lowercase hexadecimal digest string for `data[0..len)`.
std::string ComputeHashHex(
    std::string_view algorithm,
    const uint8_t* data,
    size_t len);

} // namespace inotia4::bridge::jni_bridge

#endif // INOTIA4_BRIDGE_JNI_BRIDGE_CRYPTO_HASH_H_
