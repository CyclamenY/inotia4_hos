#include "bridge/jni_bridge/crypto_hash.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

namespace inotia4::bridge::jni_bridge {
namespace {

std::string NormalizeAlgorithm(std::string_view alg) {
    std::string out;
    out.reserve(alg.size());
    for (unsigned char ch : alg) {
        if (ch == '-' || ch == '_') {
            continue;
        }
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

inline uint32_t RotL32(uint32_t v, unsigned shift) {
    return (v << shift) | (v >> (32U - shift));
}

inline uint32_t RotR32(uint32_t v, unsigned shift) {
    return (v >> shift) | (v << (32U - shift));
}

inline uint32_t ReadLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline void WriteLE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

inline uint32_t ReadBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline void WriteBE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

std::vector<uint8_t> PadMessage64(const uint8_t* data, size_t len, bool bigEndianLen) {
    std::vector<uint8_t> buf;
    buf.reserve(((len + 8) / 64 + 1) * 64);
    if (data != nullptr && len > 0) {
        buf.insert(buf.end(), data, data + len);
    }
    buf.push_back(0x80);
    while ((buf.size() % 64) != 56) {
        buf.push_back(0x00);
    }
    const uint64_t bitLen = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        const unsigned shift = bigEndianLen ? static_cast<unsigned>((7 - i) * 8) : static_cast<unsigned>(i * 8);
        buf.push_back(static_cast<uint8_t>((bitLen >> shift) & 0xFF));
    }
    return buf;
}

std::vector<uint8_t> ComputeMd5(const uint8_t* data, size_t len) {
    static constexpr std::array<uint32_t, 64> k = {
        0xd76aa478U, 0xe8c7b756U, 0x242070dbU, 0xc1bdceeeU,
        0xf57c0fafU, 0x4787c62aU, 0xa8304613U, 0xfd469501U,
        0x698098d8U, 0x8b44f7afU, 0xffff5bb1U, 0x895cd7beU,
        0x6b901122U, 0xfd987193U, 0xa679438eU, 0x49b40821U,
        0xf61e2562U, 0xc040b340U, 0x265e5a51U, 0xe9b6c7aaU,
        0xd62f105dU, 0x02441453U, 0xd8a1e681U, 0xe7d3fbc8U,
        0x21e1cde6U, 0xc33707d6U, 0xf4d50d87U, 0x455a14edU,
        0xa9e3e905U, 0xfcefa3f8U, 0x676f02d9U, 0x8d2a4c8aU,
        0xfffa3942U, 0x8771f681U, 0x6d9d6122U, 0xfde5380cU,
        0xa4beea44U, 0x4bdecfa9U, 0xf6bb4b60U, 0xbebfbc70U,
        0x289b7ec6U, 0xeaa127faU, 0xd4ef3085U, 0x04881d05U,
        0xd9d4d039U, 0xe6db99e5U, 0x1fa27cf8U, 0xc4ac5665U,
        0xf4292244U, 0x432aff97U, 0xab9423a7U, 0xfc93a039U,
        0x655b59c3U, 0x8f0ccc92U, 0xffeff47dU, 0x85845dd1U,
        0x6fa87e4fU, 0xfe2ce6e0U, 0xa3014314U, 0x4e0811a1U,
        0xf7537e82U, 0xbd3af235U, 0x2ad7d2bbU, 0xeb86d391U,
    };
    static constexpr std::array<unsigned, 64> s = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
    };

    const std::vector<uint8_t> msg = PadMessage64(data, len, false);
    uint32_t a0 = 0x67452301U;
    uint32_t b0 = 0xefcdab89U;
    uint32_t c0 = 0x98badcfeU;
    uint32_t d0 = 0x10325476U;

    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t m[16]{};
        for (size_t i = 0; i < 16; ++i) {
            m[i] = ReadLE32(&msg[offset + i * 4]);
        }
        uint32_t a = a0;
        uint32_t b = b0;
        uint32_t c = c0;
        uint32_t d = d0;

        for (size_t i = 0; i < 64; ++i) {
            uint32_t f = 0;
            size_t g = 0;
            if (i < 16) {
                f = (b & c) | ((~b) & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | ((~d) & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | (~d));
                g = (7 * i) % 16;
            }
            const uint32_t temp = d;
            d = c;
            c = b;
            b = b + RotL32(a + f + k[i] + m[g], s[i]);
            a = temp;
        }
        a0 += a;
        b0 += b;
        c0 += c;
        d0 += d;
    }

    std::vector<uint8_t> out(16);
    WriteLE32(&out[0], a0);
    WriteLE32(&out[4], b0);
    WriteLE32(&out[8], c0);
    WriteLE32(&out[12], d0);
    return out;
}

std::vector<uint8_t> ComputeSha1(const uint8_t* data, size_t len) {
    const std::vector<uint8_t> msg = PadMessage64(data, len, true);
    uint32_t h0 = 0x67452301U;
    uint32_t h1 = 0xefcdab89U;
    uint32_t h2 = 0x98badcfeU;
    uint32_t h3 = 0x10325476U;
    uint32_t h4 = 0xc3d2e1f0U;

    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t w[80]{};
        for (size_t i = 0; i < 16; ++i) {
            w[i] = ReadBE32(&msg[offset + i * 4]);
        }
        for (size_t i = 16; i < 80; ++i) {
            w[i] = RotL32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0;
        uint32_t b = h1;
        uint32_t c = h2;
        uint32_t d = h3;
        uint32_t e = h4;

        for (size_t i = 0; i < 80; ++i) {
            uint32_t f = 0;
            uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5a827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ed9eba1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8f1bbcdcU;
            } else {
                f = b ^ c ^ d;
                k = 0xca62c1d6U;
            }
            const uint32_t temp = RotL32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = RotL32(b, 30);
            b = a;
            a = temp;
        }

        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::vector<uint8_t> out(20);
    WriteBE32(&out[0], h0);
    WriteBE32(&out[4], h1);
    WriteBE32(&out[8], h2);
    WriteBE32(&out[12], h3);
    WriteBE32(&out[16], h4);
    return out;
}

std::vector<uint8_t> ComputeSha256(const uint8_t* data, size_t len) {
    static constexpr std::array<uint32_t, 64> k = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
    };

    const std::vector<uint8_t> msg = PadMessage64(data, len, true);
    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };

    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t w[64]{};
        for (size_t i = 0; i < 16; ++i) {
            w[i] = ReadBE32(&msg[offset + i * 4]);
        }
        for (size_t i = 16; i < 64; ++i) {
            const uint32_t s0 = RotR32(w[i - 15], 7) ^ RotR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = RotR32(w[i - 2], 17) ^ RotR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

        for (size_t i = 0; i < 64; ++i) {
            const uint32_t s1 = RotR32(e, 6) ^ RotR32(e, 11) ^ RotR32(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + s1 + ch + k[i] + w[i];
            const uint32_t s0 = RotR32(a, 2) ^ RotR32(a, 13) ^ RotR32(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = s0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::vector<uint8_t> out(32);
    for (size_t i = 0; i < 8; ++i) {
        WriteBE32(&out[i * 4], h[i]);
    }
    return out;
}

} // namespace

std::vector<uint8_t> ComputeHash(std::string_view algorithm, const uint8_t* data, size_t len) {
    const std::string norm = NormalizeAlgorithm(algorithm);
    if (norm == "MD5") {
        return ComputeMd5(data, len);
    }
    if (norm == "SHA1") {
        return ComputeSha1(data, len);
    }
    if (norm == "SHA256") {
        return ComputeSha256(data, len);
    }
    return {};
}

std::string ComputeHashHex(std::string_view algorithm, const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    const std::vector<uint8_t> digest = ComputeHash(algorithm, data, len);
    std::string out;
    out.reserve(digest.size() * 2);
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

} // namespace inotia4::bridge::jni_bridge
