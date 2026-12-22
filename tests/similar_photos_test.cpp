// Tests src/similar_photos.h. Runs anywhere.
#include "../src/similar_photos.h"

#include <cstdio>
#include <string>

using namespace similar;

int failures = 0;

void Check(bool ok, const std::string& what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    failures += !ok;
}

struct Picture {
    int width;
    int height;
    std::vector<uint8_t> pixels;
};

// A made-up scene: soft blobs of color. `scene` picks which one; `shift` moves
// the camera a little (in parts of the picture's width).
Picture Scene(unsigned scene, int width, int height, double shift = 0,
              double brighter = 0) {
    Picture picture = {width, height, {}};
    picture.pixels.resize(static_cast<size_t>(width) * height * 4);
    unsigned state = scene * 7919 + 17;
    auto random = [&] {
        state = state * 1103515245 + 12345;
        return (state >> 16 & 0x7FFF) / 32767.0;
    };
    struct Blob {
        double x, y, size, color[3];
    } blobs[12];
    for (Blob& blob : blobs) {
        blob = {random(), random(), 0.08 + random() * 0.2,
                {random() * 300 - 150, random() * 300 - 150,
                 random() * 300 - 150}};
    }
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            for (int c = 0; c < 3; c++) {
                double value = 128 + brighter;
                for (const Blob& blob : blobs) {
                    double dx = (x + 0.5) / width + shift - blob.x;
                    double dy = (y + 0.5) / height - blob.y;
                    value += blob.color[c] *
                             std::exp(-(dx * dx + dy * dy) /
                                      (blob.size * blob.size));
                }
                picture.pixels[(static_cast<size_t>(y) * width + x) * 4 + c] =
                    static_cast<uint8_t>(std::clamp(value, 0.0, 255.0));
            }
        }
    }
    return picture;
}

Photo Taken(const Picture& picture, int64_t taken = 0) {
    Photo photo;
    photo.look = LookAt(picture.pixels.data(), picture.width, picture.height,
                        static_cast<size_t>(picture.width) * 4);
    photo.pixels = static_cast<uint64_t>(picture.width) * picture.height;
    photo.size = photo.pixels;
    photo.taken = taken;
    return photo;
}

int main() {
    auto never = [] { return false; };
    Photo first = Taken(Scene(1, 512, 384));
    Photo smaller = Taken(Scene(1, 200, 150));
    Photo brighter = Taken(Scene(1, 512, 384, 0, 15));
    Photo moved = Taken(Scene(1, 512, 384, 0.03));
    Photo other = Taken(Scene(2, 512, 384));
    Check(Difference(first, first, Match::Strict) == 0, "the same picture");
    Check(Difference(first, smaller, Match::Strict) <= 1, "a smaller copy");
    Check(Difference(first, brighter, Match::Normal) <= 1, "a brighter copy");
    Check(Difference(first, moved, Match::Normal) <= 1, "moved a little");
    Check(Difference(first, other, Match::Loose) > 1, "another picture");
    Check(Difference(first, moved, Match::Loose) ==
              Difference(moved, first, Match::Loose),
          "the same both ways");

    // 200 different scenes, two shots of each: 200 pairs.
    std::vector<Photo> photos;
    for (unsigned scene = 0; scene < 200; scene++) {
        photos.push_back(Taken(Scene(scene, 128, 96)));
        photos.push_back(Taken(Scene(scene, 96, 72, 0.005)));
    }
    auto groups = Group(photos, Match::Normal, never);
    bool pairs = groups.size() == 200;
    for (const auto& group : groups) {
        pairs = pairs && group.size() == 2 && group[0] % 2 == 0 &&
                group[1] == group[0] + 1;
    }
    Check(pairs, "200 pairs among 400 photos");
    Check(Group(photos, Match::Normal, [] { return true; }).empty(),
          "stopping");

    // Pictures of one color have no shapes: only the same color matches.
    auto plain = [](uint8_t blue, uint8_t green, uint8_t red) {
        Picture picture = {64, 64, std::vector<uint8_t>(64 * 64 * 4)};
        for (size_t i = 0; i < picture.pixels.size(); i += 4) {
            picture.pixels[i] = blue;
            picture.pixels[i + 1] = green;
            picture.pixels[i + 2] = red;
        }
        return Taken(picture);
    };
    Check(Difference(plain(255, 255, 255), plain(255, 255, 255),
                     Match::Strict) == 0,
          "both white");
    Check(Difference(plain(255, 255, 255), plain(0, 0, 0), Match::Loose) > 1,
          "white and black");
    Check(Difference(plain(200, 60, 60), plain(60, 60, 200), Match::Loose) > 1,
          "blue and red");
    Check(Difference(plain(128, 128, 128), first, Match::Loose) > 1,
          "gray and a photo");

    // Shots taken together may differ more.
    Photo a = first;
    Photo b = first;
    b.look.shapes ^= 0x7FFF;  // 15 of 64
    Check(Difference(a, b, Match::Normal) > 1, "too different");
    a.taken = 1000000;
    b.taken = 1000059;
    Check(Difference(a, b, Match::Normal) <= 1, "taken together");
    Check(Difference(a, b, Match::Strict) > 1, "taken together, strict");
    b.taken = 1000061;
    Check(Difference(a, b, Match::Normal) > 1, "taken apart");

    // Small steps don't add up to one group.
    std::vector<Photo> steps(6, first);
    for (int i = 0; i < 6; i++) {
        steps[i].look.shapes = (uint64_t{1} << i * 6) - 1;
    }
    bool close = true;
    for (const auto& group : Group(steps, Match::Normal, never)) {
        for (size_t i : group) {
            for (size_t j : group) {
                close = close && Difference(steps[i], steps[j],
                                            Match::Normal) <= 1;
            }
        }
    }
    Check(close, "all photos in a group are alike");
    auto like = Like(steps, 3, Match::Normal);
    Check(like.size() == 5 && like[0] == 3, "photos like one of them");

    // The best one
    std::vector<Photo> shots(4, first);
    for (Photo& shot : shots) {
        shot.pixels = 12000000;
        shot.size = 3000000;
        shot.look.sharpness = 50;
    }
    shots[2].look.sharpness = 80;
    Check(Best(shots, {0, 1, 2, 3}) == 2, "the sharpest");
    shots[2].pixels = 1000000;
    shots[1].size = 4000000;
    Check(Best(shots, {0, 1, 2, 3}) == 1, "large ones before sharp small ones");
    Check(Best(shots, {3, 0}) == 3, "the first if they're equal");

    // Blurring makes it less sharp.
    Picture noisy = Scene(1, 256, 192);
    for (size_t i = 0; i < noisy.pixels.size(); i += 4) {
        bool dark = (i / 4 % 256 / 8 + i / 4 / 256 / 8) % 2;
        for (int c = 0; c < 3; c++) {
            noisy.pixels[i + c] = dark ? noisy.pixels[i + c] / 2
                                       : noisy.pixels[i + c];
        }
    }
    Picture blurred = noisy;
    for (int y = 1; y < 191; y++) {
        for (int x = 1; x < 255; x++) {
            for (int c = 0; c < 3; c++) {
                int sum = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        sum += noisy.pixels[((y + dy) * 256 + x + dx) * 4 + c];
                    }
                }
                blurred.pixels[(y * 256 + x) * 4 + c] =
                    static_cast<uint8_t>(sum / 9);
            }
        }
    }
    Check(Taken(blurred).look.sharpness < Taken(noisy).look.sharpness * 0.8,
          "blurry and sharp");

    // Odd sizes
    for (auto [width, height] : {std::pair{1, 1}, {1, 500}, {500, 1}, {2, 3},
                                 {33, 31}}) {
        Taken(Scene(3, width, height));
    }
    LookAt(nullptr, 0, 0, 0);
    Check(true, "tiny pictures");

    printf("%d failed\n", failures);
    return failures != 0;
}
