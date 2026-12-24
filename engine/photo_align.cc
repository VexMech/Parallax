// Making the photos agree with each other on the mesh. Neither the phone's places nor the mesh are exact: the same mark
// lands up to a few cm apart in different photos, which would show at every seam. As in "Color Map Optimization for 3D
// Reconstruction with Consumer Depth Cameras" (Zhou and Koltun 2014), points on the surface get the mean of all photos,
// every photo moves to match those means, and this repeats; first the camera's place, then a little bending of the photo
// for what is left. Works on the small structures of the brightness only, so exposure doesn't matter.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <functional>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

#include "texture.h"

namespace parallax {

namespace {

const int kShrink = 4;               // the photos are compared at this fraction of their size
const size_t kPoints = 120000;       // on the surface
const size_t kMostSights = 25000;    // of them per photo
const int kDepthShrink = 6;          // hidden points are found at this fraction
const float kHidden = 0.03f;         // m; behind something else by this much
const float kFlattest = 0.35f;       // cosine; photos seeing a point from flatter don't say much about it
const int kCoarseRounds = 40, kFineRounds = 25, kBendRounds = 25;
const float kNoise = 0.15f;          // usual difference between two photos (of the filtered brightness)
const float kPlaceError = 0.02f;     // m, expected error of the phone's place
const float kTurnError = 0.02f;      // radians
const float kFarthest = 0.05f;       // m; a photo that moved further found the wrong place, e.g. on a regular pattern
const float kBendError = 12, kBendStep = 3;  // photo pixels: expected bending, and its change from one grid point to the next

struct Grey {
    int width = 0, height = 0;
    std::vector<int8_t> values;      // filtered: 100 = twice as bright as around it, about
};

// One point seen in one photo.
struct Sight {
    uint32_t point;
    float weight, value;
};

void Blur(std::vector<float>& image, int width, int height, float sigma) {
    const int radius = (int)std::ceil(2.5f * sigma);
    std::vector<float> kernel(radius + 1), line;
    float sum = 0;
    for (int i = 0; i <= radius; ++i) sum += (i ? 2 : 1) * (kernel[i] = std::exp(-0.5f * i * i / (sigma * sigma)));
    for (float& k : kernel) k /= sum;
    const auto along = [&](size_t start, size_t step, int count) {
        line.resize(count + 2 * radius);
        for (int i = -radius; i < count + radius; ++i) line[i + radius] = image[start + step * glm::clamp(i, 0, count - 1)];
        for (int i = 0; i < count; ++i) {
            const float* at = &line[i + radius];
            float value = kernel[0] * at[0];
            for (int k = 1; k <= radius; ++k) value += kernel[k] * (at[-k] + at[k]);
            image[start + step * i] = value;
        }
    };
    for (int y = 0; y < height; ++y) along((size_t)y * width, 1, width);
    for (int x = 0; x < width; ++x) along(x, width, height);
}

// The brightness compared with that around it.
Grey Filter(std::vector<float> image, int width, int height, float fine, float wide) {
    std::vector<float> around = image;
    Blur(image, width, height, fine);
    Blur(around, width, height, wide);
    Grey out{width, height, std::vector<int8_t>(image.size())};
    for (size_t i = 0; i < image.size(); ++i)
        out.values[i] = (int8_t)std::lround(glm::clamp((image[i] - around[i]) * 144.0f, -127.0f, 127.0f));
    return out;
}

// Value and slope between the pixels.
bool Sample(const Grey& image, const glm::vec2& at, float& value, glm::vec2& slope) {
    if (!(at.x >= 1 && at.y >= 1 && at.x < image.width - 2 && at.y < image.height - 2)) return false;
    const int x = (int)at.x, y = (int)at.y;
    const float fx = at.x - x, fy = at.y - y;
    const int8_t* p = &image.values[(size_t)y * image.width + x];
    const int w = image.width;
    const auto mix = [&](const int8_t* q) { return (q[0] * (1 - fx) + q[1] * fx) * (1 - fy) + (q[w] * (1 - fx) + q[w + 1] * fx) * fy; };
    value = mix(p) / 100;
    slope = glm::vec2(mix(p + 1) - mix(p - 1), mix(p + w) - mix(p - w)) / 200.0f;
    return true;
}

// f(0) .. f(count - 1), on a few threads. An exception (no memory) comes out here, after all of them have stopped.
template <typename F>
void ForEach(size_t count, const F& f) {
    std::atomic<size_t> next{0};
    std::mutex mutex;
    std::exception_ptr error;
    const auto work = [&] {
        try {
            for (size_t i; (i = next++) < count;) f(i);
        } catch (...) {
            next = count;
            std::lock_guard<std::mutex> lock(mutex);
            if (!error) error = std::current_exception();
        }
    };
    std::vector<std::thread> threads;
    threads.reserve(3);
    try {
        for (unsigned i = 1; i < std::min(4u, std::thread::hardware_concurrency()); ++i) threads.emplace_back(work);
    } catch (const std::system_error&) {}  // no more threads: those there are do it
    work();
    for (std::thread& thread : threads) thread.join();
    if (error) std::rethrow_exception(error);
}

// Solves a x = b for a symmetric positive matrix of size n whose entries further than `band` from the diagonal are 0
// (only the lower half is read). x replaces b.
bool Solve(std::vector<double>& a, std::vector<double>& b, int n, int band) {
    for (int j = 0; j < n; ++j) {
        const int first = std::max(0, j - band);
        double d = a[j * n + j];
        for (int k = first; k < j; ++k) d -= a[j * n + k] * a[j * n + k];
        if (!(d > 0)) return false;
        d = a[j * n + j] = std::sqrt(d);
        for (int i = j + 1; i <= std::min(n - 1, j + band); ++i) {
            double s = a[i * n + j];
            for (int k = std::max(first, i - band); k < j; ++k) s -= a[i * n + k] * a[j * n + k];
            a[i * n + j] = s / d;
        }
    }
    for (int i = 0; i < n; ++i) {
        for (int k = std::max(0, i - band); k < i; ++k) b[i] -= a[i * n + k] * b[k];
        b[i] /= a[i * n + i];
    }
    for (int i = n - 1; i >= 0; --i) {
        for (int k = i + 1; k <= std::min(n - 1, i + band); ++k) b[i] -= a[k * n + i] * b[k];
        b[i] /= a[i * n + i];
    }
    return true;
}

// A small turn and shift.
glm::mat4 Motion(const glm::vec3& turn, const glm::vec3& shift) {
    const float angle = glm::length(turn);
    glm::mat3 r(1.0f);
    if (angle > 1e-9f) {
        const glm::vec3 u = turn / angle;
        const glm::mat3 cross(0, u.z, -u.y, -u.z, 0, u.x, u.y, -u.x, 0);
        r = glm::mat3(1.0f) + std::sin(angle) * cross + (1 - std::cos(angle)) * cross * cross;
    }
    glm::mat4 out(r);
    out[3] = glm::vec4(shift, 1);
    return out;
}

class Aligner {
public:
    Aligner(const Mesh& mesh, const std::vector<View>& views, std::vector<PhotoPlace>& places)
        : mesh_(mesh), views_(views), places_(places), start_(places), sights_(views.size()), change_(views.size(), {0, 0, 0, 0, 0, 0}) {}

    void Run(const LoadPhoto& load, const std::function<void(int)>& progress) {
        progress_ = progress;
        MakePoints();
        std::vector<Grey> coarse(views_.size()), fine(views_.size());
        Photo photo;
        for (int v = 0; v < (int)views_.size(); ++v) {
            Show((v + 1.0) / views_.size() / 3);
            if (views_[v].width <= 0 || views_[v].height <= 0) continue;
            if (!load(v, kShrink, photo) || photo.width < 16 || photo.height < 16) continue;
            std::vector<float> grey((size_t)photo.width * photo.height), half;
            for (size_t i = 0; i < grey.size(); ++i) {
                const uint8_t* p = &photo.rgb[i * 3];
                grey[i] = std::log(0.3f * p[0] + 0.6f * p[1] + 0.1f * p[2] + 10);  // + 10: noise in the dark
            }
            const int w = photo.width / 2, h = photo.height / 2;
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                const float* p = &grey[(size_t)2 * y * photo.width + 2 * x];
                half.push_back((p[0] + p[1] + p[photo.width] + p[photo.width + 1]) / 4);
            }
            coarse[v] = Filter(std::move(half), w, h, 2.0f, 10.0f);
            fine[v] = Filter(std::move(grey), photo.width, photo.height, 1.2f, 8.0f);
            FindSights(v);
        }
        Rounds(coarse, kCoarseRounds, false);
        PutBack();
        std::vector<Grey>().swap(coarse);
        Rounds(fine, kFineRounds, false);
        PutBack();
        Rounds(fine, kBendRounds, true);
    }

private:
    void MakePoints() {
        const size_t count = mesh_.triangles.size();
        std::vector<double> area(count + 1, 0);
        for (size_t t = 0; t < count; ++t) area[t + 1] = area[t] + glm::length(Across(t));
        if (!(area[count] > 0)) return;
        std::mt19937 random(1);
        std::uniform_real_distribution<float> any(0, 1);
        size_t t = 0;
        for (size_t i = 0; i < kPoints; ++i) {
            const double at = area[count] * (i + 0.5) / kPoints;
            while (t + 1 < count && area[t + 1] <= at) ++t;
            float a = any(random), b = any(random);
            if (a + b > 1) a = 1 - a, b = 1 - b;
            const glm::uvec3 v = mesh_.triangles[t];
            points_.push_back(mesh_.vertices[v.x] * (1 - a - b) + mesh_.vertices[v.y] * a + mesh_.vertices[v.z] * b);
            normals_.push_back(glm::normalize(Across(t)));
        }
    }
    glm::vec3 Across(size_t t) const {
        const glm::uvec3 v = mesh_.triangles[t];
        return glm::cross(mesh_.vertices[v.y] - mesh_.vertices[v.x], mesh_.vertices[v.z] - mesh_.vertices[v.x]);
    }

    void FindSights(int v) {
        const View& view = views_[v];
        Camera small = view.camera;
        small.fx /= kDepthShrink, small.fy /= kDepthShrink, small.cx /= kDepthShrink, small.cy /= kDepthShrink;
        const int width = view.width / kDepthShrink, height = view.height / kDepthShrink;
        const std::vector<float> depth = DrawDepth(mesh_, places_[v].to_camera, small, width, height);
        for (uint32_t i = 0; i < points_.size(); ++i) {
            const glm::vec3 p(places_[v].to_camera * glm::vec4(points_[i], 1.0f));
            if (p.z < 0.1f) continue;
            const int x = ToInt(std::round(small.fx * p.x / p.z + small.cx), 0, width), y = ToInt(std::round(small.fy * p.y / p.z + small.cy), 0, height);
            if (x < 1 || y < 1 || x >= width - 1 || y >= height - 1) continue;
            const glm::vec3 normal = glm::mat3(places_[v].to_camera) * normals_[i];
            const float cosine = -glm::dot(normal, p) / glm::length(p);
            if (!(cosine > kFlattest)) continue;
            bool hidden = false;  // or right beside something in front of it
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                const float d = depth[(size_t)(y + dy) * width + x + dx];
                hidden = hidden || (d > 0 && d < p.z - kHidden - 2 * p.z / small.fx / cosine);
            }
            if (!hidden) sights_[v].push_back({i, cosine * cosine / (1 + p.z * p.z), 0});
        }
        // The same points for all photos: they are compared at those that others see too.
        if (sights_[v].size() > kMostSights) {
            const auto order = [](const Sight& s) { return s.point * 2654435761u; };  // as good as random, no two the same
            std::nth_element(sights_[v].begin(), sights_[v].begin() + kMostSights, sights_[v].end(),
                             [&](const Sight& a, const Sight& b) { return order(a) < order(b); });
            sights_[v].resize(kMostSights);
            std::sort(sights_[v].begin(), sights_[v].end(), [](const Sight& a, const Sight& b) { return a.point < b.point; });
        }
        sights_[v].shrink_to_fit();
    }

    void PutBack() {
        for (size_t v = 0; v < places_.size(); ++v) {
            const glm::vec3 now(glm::inverse(places_[v].to_camera)[3]), before(glm::inverse(start_[v].to_camera)[3]);
            if (glm::distance(now, before) <= kFarthest) continue;
            places_[v] = start_[v];
            change_[v].fill(0);
        }
    }

    void Rounds(const std::vector<Grey>& images, int rounds, bool bend) {
        std::vector<float> sum(points_.size()), weight(points_.size());
        for (int round = 0; round < rounds; ++round) {
            std::fill(sum.begin(), sum.end(), 0.0f);
            std::fill(weight.begin(), weight.end(), 0.0f);
            ForEach(images.size(), [&](size_t v) {
                for (Sight& s : sights_[v]) {
                    glm::vec2 slope;
                    if (!Sample(images[v], OnImage(v, s.point, images[v]), s.value, slope)) s.value = NAN;
                }
            });
            for (const std::vector<Sight>& sights : sights_)
                for (const Sight& s : sights) {
                    if (std::isnan(s.value)) continue;
                    sum[s.point] += s.weight * s.value;
                    weight[s.point] += s.weight;
                }
            ForEach(images.size(), [&](size_t v) {
                if (sights_[v].size() < 100) return;
                bend ? Bend((int)v, images[v], sum, weight) : Move((int)v, images[v], sum, weight);
            });
            Show(1 / 3.0 + 2 / 3.0 * ++rounds_ / (kCoarseRounds + kFineRounds + kBendRounds));
        }
    }

    // Reading the photos and the rounds take longest: both are shown, as if they were photos.
    void Show(double part) {
        const int now = (int)std::ceil(part * views_.size() - 1e-6);
        if (now > shown_) progress_(shown_ = now);
    }

    glm::vec2 OnImage(size_t v, uint32_t point, const Grey& image) const {
        const PhotoPlace& place = places_[v];
        const glm::vec2 at = place.At(glm::vec3(place.to_camera * glm::vec4(points_[point], 1.0f)));
        return (at + 0.5f) * glm::vec2((float)image.width / place.width, (float)image.height / place.height) - 0.5f;
    }

    // Calls f(point in the camera's axes, slope of the brightness per photo pixel, difference to the other photos, weight).
    template <typename F>
    void Compare(int v, const Grey& image, const std::vector<float>& sum, const std::vector<float>& weight, const F& f) const {
        const glm::vec2 size((float)image.width / places_[v].width, (float)image.height / places_[v].height);
        for (const Sight& s : sights_[v]) {
            const float others = weight[s.point] - s.weight;
            if (std::isnan(s.value) || others < 0.02f) continue;
            float value;
            glm::vec2 slope;
            if (!Sample(image, OnImage(v, s.point, image), value, slope)) continue;
            const float off = value - (sum[s.point] - s.weight * s.value) / others;
            const float r = off / kNoise;
            // others / (others + own): a mean of few photos is as uncertain as this photo itself
            f(glm::vec3(places_[v].to_camera * glm::vec4(points_[s.point], 1.0f)), slope * size, off,
              s.weight * others / weight[s.point] / ((1 + r * r) * kNoise * kNoise));
        }
    }

    void Move(int v, const Grey& image, const std::vector<float>& sum, const std::vector<float>& weight) {
        const Camera& c = places_[v].camera;
        std::vector<double> a(36, 0), b(6, 0);
        Compare(v, image, sum, weight, [&](const glm::vec3& p, const glm::vec2& slope, float off, float w) {
            const glm::vec3 g(slope.x * c.fx / p.z, slope.y * c.fy / p.z, -(slope.x * c.fx * p.x + slope.y * c.fy * p.y) / (p.z * p.z));
            const glm::vec3 turn = glm::cross(p, g);
            const float j[6] = {turn.x, turn.y, turn.z, g.x, g.y, g.z};
            for (int k = 0; k < 6; ++k) {
                for (int l = 0; l <= k; ++l) a[k * 6 + l] += w * j[k] * j[l];
                b[k] -= w * j[k] * off;
            }
        });
        std::array<double, 6>& change = change_[v];
        for (int k = 0; k < 6; ++k) {
            const double hold = 1 / (k < 3 ? kTurnError * kTurnError : kPlaceError * kPlaceError);
            a[k * 6 + k] += hold;
            b[k] -= hold * change[k];
        }
        if (!Solve(a, b, 6, 6)) return;
        for (int k = 0; k < 6; ++k) change[k] += b[k];
        places_[v].to_camera = Motion(glm::vec3(b[0], b[1], b[2]), glm::vec3(b[3], b[4], b[5])) * places_[v].to_camera;
    }

    void Bend(int v, const Grey& image, const std::vector<float>& sum, const std::vector<float>& weight) {
        PhotoPlace& place = places_[v];
        const glm::ivec2 grid = place.Grid();
        if (place.bend.empty()) place.bend.assign(grid.x * grid.y, glm::vec2(0));
        const int n = grid.x * grid.y * 2, band = 2 * grid.x + 3;
        std::vector<double> a((size_t)n * n, 0), b(n, 0);
        Compare(v, image, sum, weight, [&](const glm::vec3& p, const glm::vec2& slope, float off, float w) {
            int index[4];
            float part[4];
            place.Corners(place.Straight(p), index, part);
            for (int k = 0; k < 8; ++k) {
                const int row = index[k / 2] * 2 + k % 2;
                const float jk = part[k / 2] * slope[k % 2];
                for (int l = 0; l < 8; ++l) {
                    const int column = index[l / 2] * 2 + l % 2;
                    if (column <= row) a[(size_t)row * n + column] += w * jk * part[l / 2] * slope[l % 2];
                }
                b[row] -= w * jk * off;
            }
        });
        const double hold = 1 / (kBendError * kBendError), stiff = 1 / (kBendStep * kBendStep);
        for (int y = 0; y < grid.y; ++y) for (int x = 0; x < grid.x; ++x) for (int k = 0; k < 2; ++k) {
            const int i = y * grid.x + x, row = i * 2 + k;
            a[(size_t)row * n + row] += hold;
            b[row] -= hold * place.bend[i][k];
            for (int side = 0; side < 2; ++side) {
                if (side ? y + 1 == grid.y : x + 1 == grid.x) continue;
                const int j = i + (side ? grid.x : 1), other = j * 2 + k;
                a[(size_t)row * n + row] += stiff;
                a[(size_t)other * n + other] += stiff;
                a[(size_t)other * n + row] -= stiff;
                const double d = stiff * (place.bend[j][k] - place.bend[i][k]);
                b[row] += d;
                b[other] -= d;
            }
        }
        if (!Solve(a, b, n, band)) return;
        for (int i = 0; i < n; ++i) place.bend[i / 2][i % 2] += (float)b[i];
    }

    const Mesh& mesh_;
    std::function<void(int)> progress_;
    int shown_ = 0, rounds_ = 0;
    const std::vector<View>& views_;
    std::vector<PhotoPlace>& places_;
    const std::vector<PhotoPlace> start_;
    std::vector<glm::vec3> points_, normals_;
    std::vector<std::vector<Sight>> sights_;      // of each photo
    std::vector<std::array<double, 6>> change_;   // of each place so far: turn, shift
};

}  // namespace

PhotoPlace::PhotoPlace(const View& view)
    : to_camera(glm::inverse(view.camera_to_world)), camera(view.camera), width(view.width), height(view.height) {}

glm::ivec2 PhotoPlace::Grid() const {
    const float cell = std::max(width, height) / 14.0f;
    return glm::ivec2((int)std::ceil(width / cell - 0.01f), (int)std::ceil(height / cell - 0.01f)) + 1;
}

void PhotoPlace::Corners(const glm::vec2& at, int* index, float* part) const {
    const glm::ivec2 grid = Grid();
    glm::vec2 on = (at + 0.5f) * glm::vec2(grid - 1) / glm::vec2(width, height);
    for (int k = 0; k < 2; ++k) on[k] = on[k] > 0 ? std::min(on[k], grid[k] - 1.0f) : 0;  // 0 also for not a number
    const int x = std::min((int)on.x, grid.x - 2), y = std::min((int)on.y, grid.y - 2);
    const float fx = on.x - x, fy = on.y - y;
    for (int k = 0; k < 4; ++k) {
        index[k] = (y + k / 2) * grid.x + x + k % 2;
        part[k] = (k % 2 ? fx : 1 - fx) * (k / 2 ? fy : 1 - fy);
    }
}

glm::vec2 PhotoPlace::At(const glm::vec3& p) const {
    glm::vec2 at = Straight(p);
    if (bend.empty()) return at;
    int index[4];
    float part[4];
    Corners(at, index, part);
    for (int k = 0; k < 4; ++k) at += part[k] * bend[index[k]];
    return at;
}

void AlignPhotos(const Mesh& mesh, const std::vector<View>& views, const LoadPhoto& load,
                 const std::function<void(int done)>& progress, std::vector<PhotoPlace>& places) {
    places.clear();
    for (const View& view : views) places.emplace_back(view);
    Aligner(mesh, views, places).Run(load, progress);
}

}  // namespace parallax
