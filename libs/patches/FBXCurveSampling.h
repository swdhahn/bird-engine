#pragma once

// Added to Assimp by Bird's libs/patches/assimp-fbx.cmake.
//
// Assimp joins the keys of an animation curve with straight lines, whereas most
// FBX curves are cubic and sparsely keyed. This header replaces such a curve by
// samples dense enough that straight lines follow it faithfully.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace Assimp {
namespace FBX {
namespace CurveSampling {

constexpr int64_t kTicksPerSecond = 46186158000;
constexpr int64_t kTicksPerSample = kTicksPerSecond / 30;
/** Keys closer together than this would coincide once times become floats. */
constexpr int64_t kMinTickGap = kTicksPerSecond / 1000;
/** Refuses to fill absurd gaps, which only a malformed file contains. */
constexpr int64_t kMaxSamplesPerSegment = 30 * 60 * 60;

enum KeyFlag : unsigned {
    KeyFlag_Constant = 0x2,
    KeyFlag_Cubic = 0x8,
    KeyFlag_UserTangent = 0x400,
    KeyFlag_Clamp = 0x1000,
    KeyFlag_TimeIndependent = 0x2000,
    KeyFlag_ClampProgressive = 0x4000,
    KeyFlag_WeightedRight = 0x1000000,
    KeyFlag_WeightedNextLeft = 0x2000000
};

/** The Bezier handles between one key and the next. */
struct Segment {
    double startSlope = 0.0;    // value per second
    double endSlope = 0.0;
    double startWeight = 1.0 / 3.0;    // fraction of the segment's duration
    double endWeight = 1.0 / 3.0;
};

inline double secondsBetween(int64_t from, int64_t to) {
    return static_cast<double>(to - from) / static_cast<double>(kTicksPerSecond);
}

/**
 * Slope through key i where the author left it to the software. Tangent bias
 * and TCB parameters are not evaluated; such keys use the unbiased slope.
 */
inline double automaticSlope(const std::vector<int64_t> &keys, const std::vector<float> &values,
        size_t i, unsigned flags) {
    const bool hasPrevious = i > 0, hasNext = i + 1 < keys.size();
    const double before = hasPrevious ? secondsBetween(keys[i - 1], keys[i]) : 0.0;
    const double after = hasNext ? secondsBetween(keys[i], keys[i + 1]) : 0.0;
    const double rise = hasPrevious ? static_cast<double>(values[i]) - values[i - 1] : 0.0;
    const double nextRise = hasNext ? static_cast<double>(values[i + 1]) - values[i] : 0.0;
    if (!hasPrevious && !hasNext) return 0.0;
    if (!hasPrevious || !hasNext) {
        if (flags & KeyFlag_ClampProgressive) return 0.0;
        if ((flags & KeyFlag_Clamp) && rise + nextRise == 0.0) return 0.0;
        return (rise + nextRise) / (before + after);
    }
    if ((flags & KeyFlag_Clamp) && (rise == 0.0 || nextRise == 0.0)) return 0.0;

    double slope = (rise + nextRise) / (before + after);
    if (!(flags & KeyFlag_TimeIndependent)) {
        const double share = before / (before + after);
        slope = 0.5 * slope + 0.5 * (rise / before * (1.0 - share) + nextRise / after * share);
    }
    if (flags & KeyFlag_ClampProgressive) {
        // A handle may not pass the neighbouring key's value.
        const double sign = slope < 0.0 ? -1.0 : 1.0;
        const double limit = 3.0 * std::min(sign * rise / before, sign * nextRise / after);
        slope = sign * std::min(sign * slope, std::max(limit, 0.0));
    }
    return slope;
}

/** Value of a segment at a fraction of its duration. */
inline double evaluate(const Segment &segment, double duration, double start, double end, double fraction) {
    const double x1 = segment.startWeight, x2 = 1.0 - segment.endWeight;
    const auto bezier = [](double a, double b, double c, double d, double u) {
        const double v = 1.0 - u;
        return v * v * v * a + 3.0 * v * v * u * b + 3.0 * v * u * u * c + u * u * u * d;
    };
    // Time rises monotonically with u, so bisection always converges.
    double low = 0.0, high = 1.0;
    for (int i = 0; i < 40; ++i) {
        const double middle = 0.5 * (low + high);
        (bezier(0.0, x1, x2, 1.0, middle) < fraction ? low : high) = middle;
    }
    return bezier(start, start + segment.startSlope * segment.startWeight * duration,
            end - segment.endSlope * segment.endWeight * duration, end, 0.5 * (low + high));
}

/**
 * Inserts samples between the keys of a curve; the original keys all remain.
 *
 * @param keys        key times in FBX ticks, ascending
 * @param values      one value per key
 * @param flags       KeyAttrFlags, run-length encoded
 * @param attributes  KeyAttrDataFloat: four numbers per run
 * @param repetitions KeyAttrRefCount: the number of keys each run covers
 *
 * A curve whose attributes are absent or inconsistent is left unaltered.
 */
inline void sampleCurve(std::vector<int64_t> &keys, std::vector<float> &values,
        const std::vector<unsigned> &flags, const std::vector<float> &attributes,
        const std::vector<unsigned> &repetitions) {
    if (keys.size() < 2 || flags.size() != repetitions.size() || attributes.size() != 4 * flags.size()) {
        return;
    }
    std::vector<size_t> runOf;
    for (size_t run = 0; run < repetitions.size(); ++run) {
        if (repetitions[run] > keys.size() - runOf.size()) return;
        runOf.insert(runOf.end(), repetitions[run], run);
    }
    if (runOf.size() != keys.size()) return;

    const auto isAutomatic = [&](size_t i) {
        return (flags[runOf[i]] & KeyFlag_Cubic) && !(flags[runOf[i]] & KeyFlag_UserTangent);
    };
    std::vector<int64_t> sampledKeys;
    std::vector<float> sampledValues;
    const auto add = [&](int64_t time, double value) {
        sampledKeys.push_back(time);
        sampledValues.push_back(static_cast<float>(value));
    };
    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        const int64_t from = keys[i], to = keys[i + 1];
        add(from, values[i]);
        const unsigned flag = flags[runOf[i]];
        const float *attribute = &attributes[4 * runOf[i]];
        if (flag & KeyFlag_Constant) {
            if (values[i] != values[i + 1] && to - from > 2 * kMinTickGap) add(to - kMinTickGap, values[i]);
            continue;
        }
        const double duration = secondsBetween(from, to);
        Segment segment;
        if (flag & KeyFlag_Cubic) {
            segment.startSlope = isAutomatic(i) ? automaticSlope(keys, values, i, flag) : attribute[0];
            segment.endSlope = isAutomatic(i + 1) ? automaticSlope(keys, values, i + 1, flags[runOf[i + 1]]) : attribute[1];
            // Two weights of four decimals share the bits of one float.
            uint32_t weights = 0;
            std::memcpy(&weights, &attribute[2], sizeof(weights));
            if (flag & KeyFlag_WeightedRight) segment.startWeight = std::min((weights & 0xffff) * 1e-4, 1.0);
            if (flag & KeyFlag_WeightedNextLeft) segment.endWeight = std::min((weights >> 16) * 1e-4, 1.0);
        } else {
            segment.startSlope = segment.endSlope = (static_cast<double>(values[i + 1]) - values[i]) / duration;
        }
        const bool isFlat = values[i] == values[i + 1] && segment.startSlope == 0.0 && segment.endSlope == 0.0;
        // Curves baked frame by frame are dense enough already.
        if (isFlat || (to - from) / 3 * 2 < kTicksPerSample || (to - from) / kTicksPerSample > kMaxSamplesPerSegment) {
            continue;
        }
        // One grid for all curves keeps the X, Y and Z samples of a joint together.
        for (int64_t time = from / kTicksPerSample * kTicksPerSample; time < to; time += kTicksPerSample) {
            if (time - from < kMinTickGap || to - time < kMinTickGap) continue;
            add(time, evaluate(segment, duration, values[i], values[i + 1], secondsBetween(from, time) / duration));
        }
    }
    add(keys.back(), values.back());
    keys.swap(sampledKeys);
    values.swap(sampledValues);
}

} // namespace CurveSampling
} // namespace FBX
} // namespace Assimp