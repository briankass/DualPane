// Finds photos that look alike: several shots of the same thing, and smaller,
// edited or converted copies of a picture. Nothing here needs Windows, so it
// can be tested anywhere; reading the pictures and showing them is in main.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <numeric>
#include <vector>

namespace similar {

// What a picture looks like, in a few numbers.
struct Look {
    uint64_t shapes = 0;  // Where it's lighter and darker, roughly
    std::array<uint8_t, 4 * 4 * 3> colors = {};  // Of 4 x 4 parts
    double contrast = 0;   // Close to 0 for a picture of one color
    double sharpness = 0;  // More is sharper, for pictures of the same thing
};

struct Photo {
    Look look;
    uint64_t pixels = 0;  // Width x height
    uint64_t size = 0;    // In bytes
    int64_t taken = 0;    // In seconds, or 0 if the time isn't known
};

namespace detail {

// Averages the picture down to `side` x `side` parts, whatever its shape.
// `pixels` has `channels` bytes for each one; reads the one at `channel`.
inline std::vector<double> Shrink(const uint8_t* pixels, int width, int height,
                                  size_t stride, int channels, int channel,
                                  int side) {
    std::vector<double> result(static_cast<size_t>(side) * side);
    for (int y = 0; y < side; y++) {
        int top = static_cast<int>(static_cast<int64_t>(y) * height / side);
        int bottom = std::max(
            top + 1,
            static_cast<int>(static_cast<int64_t>(y + 1) * height / side));
        for (int x = 0; x < side; x++) {
            int left = static_cast<int>(static_cast<int64_t>(x) * width / side);
            int right = std::max(
                left + 1,
                static_cast<int>(static_cast<int64_t>(x + 1) * width / side));
            uint64_t sum = 0;
            for (int row = top; row < bottom; row++) {
                const uint8_t* at = pixels + row * stride +
                                    static_cast<size_t>(left) * channels +
                                    channel;
                for (int column = left; column < right;
                     column++, at += channels) {
                    sum += *at;
                }
            }
            result[static_cast<size_t>(y) * side + x] =
                static_cast<double>(sum) / (bottom - top) / (right - left);
        }
    }
    return result;
}

}  // namespace detail

// `pixels` are blue, green, red and one unused byte each. The picture should
// be the right way up, and about 500 pixels on its longest side: how sharp two
// pictures are can only be compared at the same size.
inline Look LookAt(const uint8_t* pixels, int width, int height,
                   size_t stride) {
    Look look;
    if (width <= 0 || height <= 0) {
        return look;
    }
    constexpr int kSide = 32;
    std::vector<double> gray(kSide * kSide);
    const double weights[] = {0.114, 0.587, 0.299};
    for (int channel = 0; channel < 3; channel++) {
        std::vector<double> small =
            detail::Shrink(pixels, width, height, stride, 4, channel, kSide);
        for (size_t i = 0; i < small.size(); i++) {
            gray[i] += weights[channel] * small[i];
        }
        std::vector<double> parts =
            detail::Shrink(pixels, width, height, stride, 4, channel, 4);
        for (size_t i = 0; i < parts.size(); i++) {
            look.colors[i * 3 + channel] =
                static_cast<uint8_t>(std::lround(parts[i]));
        }
    }
    double mean = std::accumulate(gray.begin(), gray.end(), 0.0) / gray.size();
    double spread = 0;
    for (double value : gray) {
        spread += (value - mean) * (value - mean);
    }
    look.contrast = std::sqrt(spread / gray.size());

    // The slowest changes across the picture (a cosine transform): they stay
    // the same when it's resized, sharpened or saved again.
    static const auto cosines = [] {
        std::array<std::array<double, kSide>, 9> table = {};
        for (int u = 0; u < 9; u++) {
            for (int x = 0; x < kSide; x++) {
                table[u][x] =
                    std::cos((2 * x + 1) * u * 3.14159265358979 / (2 * kSide));
            }
        }
        return table;
    }();
    std::array<std::array<double, kSide>, 9> rows = {};
    for (int v = 0; v < 9; v++) {
        for (int x = 0; x < kSide; x++) {
            for (int y = 0; y < kSide; y++) {
                rows[v][x] += gray[static_cast<size_t>(y) * kSide + x] *
                              cosines[v][y];
            }
        }
    }
    std::array<double, 64> waves = {};
    size_t count = 0;
    for (int v = 0; v < 9 && count < 64; v++) {
        for (int u = 0; u < 9 && count < 64; u++) {
            if (u + v == 0 || (u == 8 && v >= 4) || (v == 8 && u >= 4)) {
                continue;  // Not the overall brightness
            }
            double sum = 0;
            for (int x = 0; x < kSide; x++) {
                sum += rows[v][x] * cosines[u][x];
            }
            waves[count++] = sum;
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (waves[i] > 0) {
            look.shapes |= uint64_t{1} << i;
        }
    }

    // How abruptly neighboring pixels change. The strongest edges tell the
    // most: a blurry background shouldn't count against a sharp subject.
    if (width >= 3 && height >= 3) {
        std::vector<uint32_t> histogram(256 * 8 + 1);
        auto light = [&](int x, int y) {
            const uint8_t* at = pixels + y * stride + static_cast<size_t>(x) * 4;
            return (at[0] * 29 + at[1] * 150 + at[2] * 77) >> 8;
        };
        uint64_t total = 0;
        for (int y = 1; y < height - 1; y++) {
            for (int x = 1; x < width - 1; x++) {
                int change = std::abs(4 * light(x, y) - light(x - 1, y) -
                                      light(x + 1, y) - light(x, y - 1) -
                                      light(x, y + 1));
                histogram[std::min<size_t>(change, histogram.size() - 1)]++;
                total++;
            }
        }
        uint64_t left = std::max<uint64_t>(1, total / 20);
        uint64_t wanted = left;
        double sum = 0;
        for (size_t i = histogram.size(); i-- > 0 && left > 0;) {
            uint64_t take = std::min<uint64_t>(left, histogram[i]);
            sum += static_cast<double>(take) * i;
            left -= take;
        }
        look.sharpness = sum / wanted;
    }
    return look;
}

////////////////////////////////////////////////////////////////////////////////
// Comparing

enum class Match {
    Strict,  // The same picture, saved again
    Normal,  // And shots of the same thing
    Loose,
    Count,
};

// How different two photos are: 0 for the same, and at most 1 if they match.
// Photos taken within a minute of each other can differ more: they are
// probably of the same thing.
inline double Difference(const Photo& a, const Photo& b, Match match) {
    constexpr double kNo = 1e9;
    static const int limits[] = {5, 12, 16};
    static const int burstLimits[] = {5, 19, 23};
    static const double colorLimits[] = {14, 26, 36};
    int level = static_cast<int>(match);
    bool burst = a.taken && b.taken && std::llabs(a.taken - b.taken) <= 60;
    int shapes = std::popcount(a.look.shapes ^ b.look.shapes);
    int limit = burst ? burstLimits[level] : limits[level];
    // Pictures of about one color have no shapes to compare.
    bool plain = a.look.contrast < 3 || b.look.contrast < 3;
    if (!plain && shapes > limit) {
        return kNo;
    }
    double colors = 0;
    for (size_t i = 0; i < a.look.colors.size(); i++) {
        colors += std::abs(a.look.colors[i] - b.look.colors[i]);
    }
    colors /= a.look.colors.size();
    if (colors > (plain ? 2 : colorLimits[level])) {
        return kNo;
    }
    return plain ? colors / 2 : static_cast<double>(shapes) / limit;
}

// Groups photos that look alike; each one looks like all others in its group,
// so a series of small changes doesn't end up as one group. Photos keep their
// order. Returns their numbers, only for groups of two or more.
template <typename Cancelled>
std::vector<std::vector<size_t>> Group(const std::vector<Photo>& photos,
                                       Match match, Cancelled cancelled) {
    std::vector<std::vector<size_t>> groups;
    for (size_t i = 0; i < photos.size(); i++) {
        if (cancelled()) {
            return {};
        }
        size_t best = groups.size();
        double least = 1.0000001;
        for (size_t j = 0; j < groups.size(); j++) {
            double most = 0;
            for (size_t other : groups[j]) {
                most = std::max(most,
                                Difference(photos[i], photos[other], match));
                if (most >= least) {
                    break;
                }
            }
            if (most < least) {
                least = most;
                best = j;
            }
        }
        if (best == groups.size()) {
            groups.push_back({i});
        } else {
            groups[best].push_back(i);
        }
    }
    std::erase_if(groups, [](const auto& group) { return group.size() < 2; });
    return groups;
}

// The photos that look like this one, with itself first.
inline std::vector<size_t> Like(const std::vector<Photo>& photos, size_t target,
                                Match match) {
    std::vector<std::pair<double, size_t>> found;
    for (size_t i = 0; i < photos.size(); i++) {
        double difference = Difference(photos[target], photos[i], match);
        if (i != target && difference <= 1) {
            found.push_back({difference, i});
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::vector<size_t> result = {target};
    for (const auto& entry : found) {
        result.push_back(entry.second);
    }
    return result;
}

// The one to keep: of those with about the most pixels, the sharpest one. If
// they're as sharp, the largest file.
inline size_t Best(const std::vector<Photo>& photos,
                   const std::vector<size_t>& group) {
    uint64_t most = 0;
    for (size_t i : group) {
        most = std::max(most, photos[i].pixels);
    }
    double sharpest = 0;
    auto large = [&](size_t i) { return photos[i].pixels >= most / 10 * 8; };
    for (size_t i : group) {
        if (large(i)) {
            sharpest = std::max(sharpest, photos[i].look.sharpness);
        }
    }
    size_t best = group.front();
    bool found = false;
    for (size_t i : group) {
        if (large(i) && photos[i].look.sharpness >= sharpest * 0.97 &&
            (!found || photos[i].size > photos[best].size)) {
            best = i;
            found = true;
        }
    }
    return best;
}

}  // namespace similar
