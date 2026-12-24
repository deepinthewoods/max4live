#pragma once
#include <cstdint>

namespace tn {

// Fast, zero-allocation, deterministic SplitMix64 PRNG for seeded MIDI rhythms & note gates
class SeededPrng
{
public:
    SeededPrng() { reseed (1299709ULL); }

    void reseed (uint64_t seedValue) noexcept
    {
        state = seedValue ^ 0x9E3779B97F4A7C15ULL;
        // Warm up once so small consecutive integer seeds diverge immediately
        (void) nextU64();
    }

    // Exact prime multiplier matching [TN] Note Dropper: (coarse * 128 + fine + 1) * 1299709
    void reseedCoarseFine128 (int coarse, int fine) noexcept
    {
        const uint64_t idx = (uint64_t) (coarse * 128 + fine + 1);
        reseed (idx * 1299709ULL);
    }

    // Mite coarse/fine seed mixer: (coarse * 256 + fine + 1) * 1299709
    void reseedCoarseFine256 (int coarse, int fine) noexcept
    {
        const uint64_t idx = (uint64_t) (coarse * 256 + fine + 1);
        reseed (idx * 1299709ULL);
    }

    uint64_t nextU64() noexcept
    {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    // Uniform float in [0.0, 1.0)
    float nextFloat01() noexcept
    {
        return (float) ((nextU64() >> 40) * (1.0 / 16777216.0));
    }

    // Uniform float in [0.0, 100.0)
    float nextFloat0to100() noexcept
    {
        return nextFloat01() * 100.0f;
    }

private:
    uint64_t state = 0;
};

} // namespace tn
