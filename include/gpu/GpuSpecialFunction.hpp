#pragma once
// The special-function unit's approximations (Part III stage 11; the stage
// 11 record): MUFU.EX2, MUFU.LG2 and MUFU.RSQ, each a table of 64 (RSQ: 128)
// segments with linear interpolation, in integer arithmetic. This is their
// meaning: the reference simulator computes them with these functions and
// the hardware (gpu.unit.sfu) with the same operations in gates. About 16
// bits are right (a linear segment of 1/64); denormal inputs and results
// are zero (flush to zero).
#include <cstdint>

namespace circuit::gpu {

// EX2: round(2^(i/64) * 2^23), i = 0..64.
inline constexpr uint32_t SFU_EX2_TABLE[65] = {0x0800000u, 0x08164d2u, 0x082cd87u, 0x0843a29u, 0x085aac3u, 0x0871f62u, 0x088980fu, 0x08a14d5u, 0x08b95c2u, 0x08d1adfu, 0x08ea43au, 0x09031dcu, 0x091c3d3u, 0x0935a2bu, 0x094f4f0u, 0x096942du, 0x09837f0u, 0x099e046u, 0x09b8d3au, 0x09d3edau, 0x09ef532u, 0x0a0b051u, 0x0a27043u, 0x0a43516u, 0x0a5fed7u, 0x0a7cd94u, 0x0a9a15bu, 0x0ab7a3au, 0x0ad583fu, 0x0af3b79u, 0x0b123f6u, 0x0b311c4u, 0x0b504f3u, 0x0b6fd92u, 0x0b8fbafu, 0x0baff5bu, 0x0bd08a4u, 0x0bf179au, 0x0c12c4du, 0x0c346cdu, 0x0c5672au, 0x0c78d75u, 0x0c9b9beu, 0x0cbec15u, 0x0ce248cu, 0x0d06334u, 0x0d2a81eu, 0x0d4f35bu, 0x0d744fdu, 0x0d99d16u, 0x0dbfbb8u, 0x0de60f5u, 0x0e0ccdfu, 0x0e33f89u, 0x0e5b907u, 0x0e8396au, 0x0eac0c7u, 0x0ed4f30u, 0x0efe4bau, 0x0f28177u, 0x0f5257du, 0x0f7d0dfu, 0x0fa83b3u, 0x0fd3e0cu, 0x1000000u};
// LG2: round(log2(1 + i/64) * 2^24), i = 0..64.
inline constexpr uint32_t SFU_LG2_TABLE[65] = {0x0000000u, 0x005b9e6u, 0x00b5d6au, 0x010eb39u, 0x01663f7u, 0x01bc842u, 0x02118b1u, 0x02655d4u, 0x02b8034u, 0x0309858u, 0x0359ebcu, 0x03a93ddu, 0x03f782du, 0x0444c1fu, 0x049101fu, 0x04dc493u, 0x05269e1u, 0x0570069u, 0x05b8887u, 0x0600296u, 0x0646eeau, 0x068cdd8u, 0x06d1fb0u, 0x07164bfu, 0x0759d50u, 0x079c9abu, 0x07dea16u, 0x081fed4u, 0x0860828u, 0x08a0650u, 0x08df989u, 0x091e20fu, 0x095c01au, 0x09993e3u, 0x09d5da0u, 0x0a11d84u, 0x0a4d3c2u, 0x0a8808cu, 0x0ac2411u, 0x0afbe80u, 0x0b35004u, 0x0b6d8cbu, 0x0ba58ffu, 0x0bdd0c8u, 0x0c1404fu, 0x0c4a7bau, 0x0c80731u, 0x0cb5ed7u, 0x0ceaed0u, 0x0d1f740u, 0x0d53848u, 0x0d87209u, 0x0dba4a4u, 0x0ded039u, 0x0e1f4e5u, 0x0e512c7u, 0x0e829fbu, 0x0eb3a9fu, 0x0ee44cdu, 0x0f148a1u, 0x0f44636u, 0x0f73da4u, 0x0fa2f04u, 0x0fd1a71u, 0x1000000u};
// RSQ: round(2^24 / sqrt(M_j)), M_j = 1 + j/64 for j < 64, 2 + (j - 64)/32 for j = 64..128.
inline constexpr uint32_t SFU_RSQ_TABLE[129] = {0x1000000u, 0x0fe05ecu, 0x0fc1764u, 0x0fa33f9u, 0x0f85b42u, 0x0f68cdcu, 0x0f4c867u, 0x0f30d8au, 0x0f15befu, 0x0efb345u, 0x0ee133eu, 0x0ec7b90u, 0x0eaebf5u, 0x0e9642au, 0x0e7e3edu, 0x0e66b02u, 0x0e4f92eu, 0x0e38e39u, 0x0e229edu, 0x0e0cc16u, 0x0df7483u, 0x0de2305u, 0x0dcd76eu, 0x0db9193u, 0x0da514au, 0x0d9166bu, 0x0d7e0cfu, 0x0d6b051u, 0x0d584cdu, 0x0d45e22u, 0x0d33c2eu, 0x0d21ed0u, 0x0d105ecu, 0x0cff162u, 0x0cee116u, 0x0cdd4edu, 0x0cccccdu, 0x0cbc89bu, 0x0cac83fu, 0x0c9cba2u, 0x0c8d2abu, 0x0c7dd45u, 0x0c6eb5au, 0x0c5fcd6u, 0x0c511a3u, 0x0c429afu, 0x0c344e6u, 0x0c26337u, 0x0c1848fu, 0x0c0a8deu, 0x0bfd012u, 0x0befa1cu, 0x0be26ebu, 0x0bd5671u, 0x0bc889fu, 0x0bbbd67u, 0x0baf4bau, 0x0ba2e8cu, 0x0b96aceu, 0x0b8a975u, 0x0b7ea74u, 0x0b72dbfu, 0x0b6734au, 0x0b5bb09u, 0x0b504f3u, 0x0b39f19u, 0x0b2416au, 0x0b0eb96u, 0x0af9d53u, 0x0ae565cu, 0x0ad166cu, 0x0abdd46u, 0x0aaaaabu, 0x0a97e62u, 0x0a85835u, 0x0a737f0u, 0x0a61d5fu, 0x0a50855u, 0x0a3f8a2u, 0x0a2ee1du, 0x0a1e89bu, 0x0a0e7f5u, 0x09fec04u, 0x09ef4a4u, 0x09e01b3u, 0x09d130eu, 0x09c2896u, 0x09b422cu, 0x09a5fb2u, 0x099810cu, 0x098a61fu, 0x097ced0u, 0x096fb06u, 0x0962aa9u, 0x0955da2u, 0x09493d9u, 0x093cd3au, 0x09309afu, 0x0924925u, 0x0918b87u, 0x090d0c3u, 0x09018c6u, 0x08f6381u, 0x08eb0e0u, 0x08e00d5u, 0x08d534fu, 0x08ca83fu, 0x08bff97u, 0x08b5948u, 0x08ab544u, 0x08a137du, 0x08973e8u, 0x088d677u, 0x0883b1eu, 0x087a1d2u, 0x0870a87u, 0x0867532u, 0x085e1c7u, 0x085503eu, 0x084c08bu, 0x08432a5u, 0x083a682u, 0x0831c1au, 0x0829362u, 0x0820c52u, 0x08186e2u, 0x081030au, 0x08080c1u, 0x0800000u};

inline constexpr uint32_t SFU_NAN = 0x7fffffffu;

// One segment: value at i, plus (value at i + 1 − value at i) × r / 2^17, r < 2^17.
inline uint32_t sfuInterpolate(uint32_t at, uint32_t next, uint32_t r) {
    if (next >= at) return at + uint32_t((uint64_t(next - at) * r) >> 17);
    return at - uint32_t((uint64_t(at - next) * r) >> 17);
}

inline uint32_t sfuEx2(uint32_t x) {
    const uint32_t s = x >> 31, e = x >> 23 & 0xff, m = x & 0x7fffff;
    if (e == 255) return m ? SFU_NAN : (s ? 0u : 0x7f800000u);
    if (e == 0) return 0x3f800000u;                       // 2^0
    const int shift = int(e) - 127;
    if (shift >= 7) return s ? 0u : 0x7f800000u;          // |x| >= 128
    const uint32_t mag = (1u << 23) | m;                  // 1.m * 2^23
    const uint32_t fixedMag = shift >= 0 ? mag << shift : (shift > -32 ? mag >> -shift : 0u);
    const int32_t X = s ? -int32_t(fixedMag) : int32_t(fixedMag); // x * 2^23, toward zero
    const int32_t n = X >> 23;                            // floor(x)
    const uint32_t f = uint32_t(X) & 0x7fffff;            // x - floor(x), 23 bits
    const uint32_t i = f >> 17, r = f & 0x1ffff;
    const uint32_t y = sfuInterpolate(SFU_EX2_TABLE[i], SFU_EX2_TABLE[i + 1], r); // 2^f * 2^23
    const int32_t E = n + 127;
    if (E >= 255) return 0x7f800000u;
    if (E <= 0) return 0u;
    return uint32_t(E) << 23 | (y - (1u << 23));
}

inline uint32_t sfuLg2(uint32_t x) {
    const uint32_t s = x >> 31, e = x >> 23 & 0xff, m = x & 0x7fffff;
    if (e == 255) return (m || s) ? SFU_NAN : 0x7f800000u;
    if (e == 0) return 0xff800000u;                       // log2(0) = -inf
    if (s) return SFU_NAN;
    const int32_t E = int32_t(e) - 127;
    const uint32_t i = m >> 17, r = m & 0x1ffff;
    const uint32_t frac = sfuInterpolate(SFU_LG2_TABLE[i], SFU_LG2_TABLE[i + 1], r); // log2(1.m) * 2^24
    const int32_t V = E * (1 << 24) + int32_t(frac);      // log2(x) * 2^24
    if (V == 0) return 0u;
    const uint32_t sign = V < 0 ? 1u : 0u;
    const uint32_t A = uint32_t(V < 0 ? -V : V);
    int p = 31;
    while (!(A >> p & 1)) --p;                            // the leading one
    const uint32_t mant = p >= 23 ? (A >> (p - 23)) & 0x7fffff : (A << (23 - p)) & 0x7fffff;
    return sign << 31 | uint32_t(p - 24 + 127) << 23 | mant;
}

inline uint32_t sfuRsq(uint32_t x) {
    const uint32_t s = x >> 31, e = x >> 23 & 0xff, m = x & 0x7fffff;
    if (e == 255) return (m || s) ? SFU_NAN : 0u;
    if (e == 0) return s << 31 | 0x7f800000u;             // 1/sqrt(+-0) = +-inf
    if (s) return SFU_NAN;
    const int32_t E = int32_t(e) - 127;
    const uint32_t q = uint32_t(E) & 1;                   // x = 2^(E - q) * M, M = 1.m * 2^q in [1, 4)
    const uint32_t j = q * 64 + (m >> 17), r = m & 0x1ffff;
    const uint32_t y = sfuInterpolate(SFU_RSQ_TABLE[j], SFU_RSQ_TABLE[j + 1], r); // 2^24 / sqrt(M), in (2^23, 2^24]
    const int32_t K = -(E - int32_t(q)) / 2;              // 1/sqrt(2^(E - q)) = 2^K
    if (y >= (1u << 24)) return uint32_t(K + 127) << 23;
    return uint32_t(K - 1 + 127) << 23 | (y - (1u << 23));
}

} // namespace circuit::gpu
