// Photos onto a finished mesh. Overview: texture.h.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#include "texture.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <random>

namespace parallax {

namespace {

// --- choosing photos
const int kLookShrink = 4;            // the photos are compared at this fraction of their size
const int kDepthShrink = 3;           // ... and hidden places found at this one
const size_t kChoices = 24;           // the best photos kept for each triangle
const float kNearest = 0.1f;          // m; anything nearer to the camera is not used
const float kSteepest = 0.1f;         // cosine of 84 degrees: photos seeing a triangle from flatter are not used
const float kFarDepth = 1.5f;         // m; at this distance a photo counts half as much as from very near
const float kOwnDepth = 0.015f;       // m; the mesh may be this much in front of itself, as it is drawn in pixels
const float kInFront = 0.05f;         // m; something this much nearer, right beside a triangle, may cover it in the photo
const int kBeside = 8;                // pixels of the depth image
const int kOpenCell = 10;             // pixels of the depth image; the ends of the mesh are found in cells of this size ...
const int kOpenCells = 5;             // ... and up to so many cells beside them something may be missing in the mesh
const float kLarge = 0.1f;            // m; in triangles with longer edges more places are looked at, this far apart / 2
const float kPartHidden = 0.1f;       // how much a photo counts that doesn't show all of a triangle
const float kFast = 0.52f;            // rad/s; a photo taken while turning this fast (30 degrees/s) counts half ...
const float kUsualDepth = 1.0f;       // m; ... or while moving as fast as that looks from here
const size_t kRated = 20000;          // about so many triangles spread over the mesh say how sharp the photos are
const int kWindow = 48;               // pixels of the photo to each side, around each of them
const float kNotFlat = 0.35f;         // cosine; photos seeing them from flatter are not rated there
const float kNoise = 0.07f;           // of the brightness (log) from pixel to pixel; places with less to see than that say nothing ...
const float kGrain = 0.028f;          // ... and in a photo with more grain than this the limit grows with it
const size_t kPlaces = 20;            // a photo is rated by at least so many
const float kAgree = 25;              // a photo whose colour differs this much from the others' counts half
const float kDoubt = 0.25f;           // a doubtful photo counts this much when the usual colour is found
const float kSeamCost = 0.03f;        // m; a seam of 1 m is as bad as this many m2 with a useless photo
const int kRounds = 40;               // of choosing

// --- colours
const float kStiff = 0.1f;            // how much the correction of colours resists changing within a piece
const float kSameColour = 15;         // two photos of the same place differ less, after their brightness was evened out
const float kFadeEdge = 0.06f;        // m; triangles with longer edges don't fade into the next photo

// --- pages
const int kCell = 4;                  // pixels; pieces are placed in steps of this
const int kPad = 2;                   // pixels around each piece
const float kUnseenTexel = 0.008f;    // m; places without a photo need no detail
const float kUnseenCoarser = 4;       // ... and at least this many times larger pixels
const int kFlatStep = 8;              // pieces of a few pixels share a colour, if theirs differ less than this; more if there is no room
const float kCoarse = 0.005f;         // m; if texture pixels get larger, a simpler mesh is tried ...
const float kWasted = 1.5f;           // ... unless they are less than this many times larger than the surface needs
const float kSimpler = 3;             // each time this many times fewer vertices
const int kSimplerTimes = 4;

const int kNone = -1;

struct Choice {
    uint16_t view;
    uint8_t colour[3];  // of the triangle in this photo
    bool doubtful;      // it may show something in front that is missing in the mesh
    float quality;      // 0..1
};

struct Edge {
    uint32_t a, b;      // the triangles on both sides
    uint32_t from, to;  // vertices
};

glm::vec3 Pixel(const Photo& photo, int x, int y) {
    x = glm::clamp(x, 0, photo.width - 1);
    y = glm::clamp(y, 0, photo.height - 1);
    const uint8_t* p = &photo.rgb[((size_t)y * photo.width + x) * 3];
    return glm::vec3(p[0], p[1], p[2]);
}

uint8_t ToByte(float value) { return (uint8_t)ToInt(value + 0.5f, 0, 255); }

// The colour between pixels; pixel i has its centre at i. Outside: that of the edge.
glm::vec3 Sample(const Photo& photo, float x, float y) {
    x = x > 0 ? std::min(x, photo.width - 1.0f) : 0;  // 0 also for not a number
    y = y > 0 ? std::min(y, photo.height - 1.0f) : 0;
    const int x0 = (int)x, y0 = (int)y;
    const float fx = x - x0, fy = y - y0;
    return (Pixel(photo, x0, y0) * (1 - fx) + Pixel(photo, x0 + 1, y0) * fx) * (1 - fy) +
           (Pixel(photo, x0, y0 + 1) * (1 - fx) + Pixel(photo, x0 + 1, y0 + 1) * fx) * fy;
}

// Sums of the squared slopes of the brightness (along x, along y, both) over all pixels above and left of each. Returns the
// grain: the usual difference of a pixel from what its neighbours let expect. Edges and shades hardly count there.
float SumSlopes(const Photo& photo, std::vector<glm::dvec3>& sums) {
    const int w = photo.width, h = photo.height;
    std::vector<float> grey((size_t)w * h);
    for (size_t i = 0; i < grey.size(); ++i) {
        const uint8_t* p = &photo.rgb[i * 3];
        grey[i] = std::log(0.3f * p[0] + 0.6f * p[1] + 0.1f * p[2] + 10);
    }
    sums.assign((size_t)(w + 1) * (h + 1), glm::dvec3(0));
    for (int y = 0; y < h; ++y) {
        glm::dvec3 row(0);
        for (int x = 0; x < w; ++x) {
            const float* p = &grey[(size_t)y * w + x];
            const float dx = x + 1 < w ? p[1] - p[0] : 0, dy = y + 1 < h ? p[w] - p[0] : 0;
            row += glm::dvec3(dx * dx, dy * dy, dx * dy);
            sums[(size_t)(y + 1) * (w + 1) + x + 1] = sums[(size_t)y * (w + 1) + x + 1] + row;
        }
    }
    std::vector<float> off;
    for (int y = 1; y + 1 < h; ++y) for (int x = 1; x + 1 < w; ++x) {
        const float *p = &grey[(size_t)y * w + x], *a = p - w, *b = p + w;
        off.push_back(std::fabs(4 * p[0] - 2 * (p[-1] + p[1] + a[0] + b[0]) + a[-1] + a[1] + b[-1] + b[1]));
    }
    if (off.empty()) return 0;
    std::nth_element(off.begin(), off.begin() + off.size() / 2, off.end());
    return off[off.size() / 2] / (6 * 0.6745f);  // as a standard deviation
}

// Calls f(x, y, weights of the corners) for every pixel whose centre is in the triangle or at most `margin` beside it.
template <typename F>
void Draw(const glm::vec2* p, float margin, int width, int height, const F& f) {
    const glm::vec2 b = p[1] - p[0], c = p[2] - p[0];
    const float area = b.x * c.y - b.y * c.x;
    if (!(std::fabs(area) > 1e-9f)) return;
    const glm::vec2 low = glm::min(p[0], glm::min(p[1], p[2])) - margin, high = glm::max(p[0], glm::max(p[1], p[2])) + margin;
    // how much a weight changes per pixel, so how far outside an edge it may go
    const float slack[3] = {margin * glm::length(p[2] - p[1]) / std::fabs(area), margin * glm::length(c) / std::fabs(area),
                            margin * glm::length(b) / std::fabs(area)};
    const int x0 = ToInt(std::ceil(low.x - 0.5f), 0, width), x1 = ToInt(std::floor(high.x - 0.5f), -1, width - 1);
    const int y0 = ToInt(std::ceil(low.y - 0.5f), 0, height), y1 = ToInt(std::floor(high.y - 0.5f), -1, height - 1);
    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
        const glm::vec2 d(x + 0.5f - p[0].x, y + 0.5f - p[0].y);
        glm::vec3 w(0, (d.x * c.y - d.y * c.x) / area, (b.x * d.y - b.y * d.x) / area);
        w.x = 1 - w.y - w.z;
        if (w.x >= -slack[0] - 1e-5f && w.y >= -slack[1] - 1e-5f && w.z >= -slack[2] - 1e-5f) f(x, y, w);
    }
}

// The smallest value around each pixel, 0 (nothing there) left out.
std::vector<float> NearestAround(const std::vector<float>& depth, int width, int height, int radius) {
    std::vector<float> rows(depth.size()), out(depth.size());
    const auto smaller = [](float a, float b) { return b > 0 && (a <= 0 || b < a) ? b : a; };
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        float best = 0;
        for (int i = std::max(0, x - radius); i <= std::min(width - 1, x + radius); ++i) best = smaller(best, depth[(size_t)y * width + i]);
        rows[(size_t)y * width + x] = best;
    }
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        float best = 0;
        for (int i = std::max(0, y - radius); i <= std::min(height - 1, y + radius); ++i) best = smaller(best, rows[(size_t)i * width + x]);
        out[(size_t)y * width + x] = best;
    }
    return out;
}

// What a photo sees of the mesh.
class Sight {
public:
    Sight(const Mesh& mesh, const View& view, const PhotoPlace& place) : view_(view), place_(place), small_(view.camera) {
        small_.fx /= kDepthShrink;
        small_.fy /= kDepthShrink;
        small_.cx = (small_.cx + 0.5f) / kDepthShrink - 0.5f;
        small_.cy = (small_.cy + 0.5f) / kDepthShrink - 0.5f;
        width_ = std::max(1, view.width / kDepthShrink);
        height_ = std::max(1, view.height / kDepthShrink);
        seen_.reserve(mesh.vertices.size());
        for (const glm::vec3& vertex : mesh.vertices) seen_.emplace_back(place.to_camera * glm::vec4(vertex, 1.0f));
        depth_ = DrawDepth(mesh, place.to_camera, small_, width_, height_);
    }

    // The corners and the middle of a triangle in the camera's axes. Returns the cosine of how steeply it is seen; <= 0: from behind.
    float Corners(const glm::uvec3& i, glm::vec3* p) const {
        p[0] = seen_[i.x], p[1] = seen_[i.y], p[2] = seen_[i.z], p[3] = (p[0] + p[1] + p[2]) / 3.0f;
        const glm::vec3 normal = glm::cross(p[1] - p[0], p[2] - p[0]);
        return -glm::dot(normal, p[3]) / (glm::length(normal) * glm::length(p[3]) + 1e-20f);
    }

    // Are those points in the photo, with nothing in front?
    bool Shows(const glm::vec3* p, float cosine) const {
        for (int k = 0; k < 4; ++k) {
            if (!(p[k].z > kNearest)) return false;
            const glm::vec2 in = place_.At(p[k]);
            if (!(in.x >= 2 && in.y >= 2 && in.x <= view_.width - 3 && in.y <= view_.height - 3) || Hidden(p[k], cosine)) return false;
        }
        return true;
    }

    // Something may cover a large triangle between those points.
    bool ShowsAll(const glm::vec3* p, float cosine) const {
        const float longest = std::max({glm::distance(p[0], p[1]), glm::distance(p[1], p[2]), glm::distance(p[2], p[0])});
        if (longest <= kLarge) return true;
        const int n = ToInt(std::ceil(2 * longest / kLarge), 2, 40);
        for (int a = 0; a <= n; ++a) for (int b = 0; a + b <= n; ++b)
            if (Hidden((p[0] * (float)a + p[1] * (float)b + p[2] * (float)(n - a - b)) / (float)n, cosine)) return false;
        return true;
    }

    // Where the mesh ends: edges of only one triangle that this photo sees.
    void FindOpen(const std::vector<glm::uvec2>& edges) {
        const int w = width_ / kOpenCell + 1, h = height_ / kOpenCell + 1;
        std::vector<float> ends((size_t)w * h, 0);
        for (const glm::uvec2& edge : edges) {
            const glm::vec3 a = seen_[edge.x], b = seen_[edge.y];
            if (!(a.z > kNearest && b.z > kNearest)) continue;
            const int n = std::min(1000, 1 + (int)std::min(1000.0f, glm::distance(OnDepth(a), OnDepth(b)) * 2 / kOpenCell));
            for (int i = 0; i <= n; ++i) {
                const glm::vec3 q = glm::mix(a, b, (float)i / n);
                const glm::vec2 on = OnDepth(q);
                if (!(on.x >= 0 && on.y >= 0 && on.x < width_ && on.y < height_) || Hidden(q, 1)) continue;
                float& end = ends[(size_t)((int)on.y / kOpenCell) * w + (int)on.x / kOpenCell];
                if (end <= 0 || q.z < end) end = q.z;
            }
        }
        open_ = NearestAround(ends, w, h, kOpenCells);
    }

    // Does the mesh end near it, in front of it? Then a missing part of the mesh may cover it in the photo.
    bool MaybeCovered(const glm::vec3* p, float cosine) const {
        const glm::ivec2 at = At(p[3]);
        const float end = open_[(size_t)(at.y / kOpenCell) * (width_ / kOpenCell + 1) + at.x / kOpenCell];
        return end > 0 && end < p[3].z - kInFront - kOpenCells * kOpenCell * p[3].z / small_.fx * Slope(cosine);
    }

    void FindNearest() { nearest_ = NearestAround(depth_, width_, height_, kBeside); }  // makes Covered faster for many triangles

    // Is there something nearer right beside it, that could cover it if the shape or the photo's place is a little wrong?
    bool Covered(const glm::vec3* p, float cosine) const {
        const glm::ivec2 at = At(p[3]);
        float beside = 0;
        if (!nearest_.empty()) {
            beside = nearest_[(size_t)at.y * width_ + at.x];
        } else {
            for (int y = std::max(0, at.y - kBeside); y <= std::min(height_ - 1, at.y + kBeside); ++y)
                for (int x = std::max(0, at.x - kBeside); x <= std::min(width_ - 1, at.x + kBeside); ++x) {
                    const float d = depth_[(size_t)y * width_ + x];
                    if (d > 0 && (beside <= 0 || d < beside)) beside = d;
                }
        }
        return beside > 0 && beside < p[3].z - kInFront - 2 * kBeside * p[3].z / small_.fx * Slope(cosine);
    }

private:
    static float Slope(float cosine) { return std::sqrt(1 - cosine * cosine) / cosine; }
    glm::vec2 OnDepth(const glm::vec3& p) const { return {small_.fx * p.x / p.z + small_.cx, small_.fy * p.y / p.z + small_.cy}; }
    glm::ivec2 At(const glm::vec3& p) const {
        const glm::vec2 on = OnDepth(p);
        return {ToInt(std::round(on.x), 0, width_ - 1), ToInt(std::round(on.y), 0, height_ - 1)};
    }
    bool Hidden(const glm::vec3& q, float cosine) const {
        const glm::ivec2 at = At(q);
        const float d = depth_[(size_t)at.y * width_ + at.x];
        return d > 0 && d < q.z - kOwnDepth - std::min(0.05f, 2 * q.z / small_.fx * Slope(cosine));
    }

    const View& view_;
    const PhotoPlace& place_;
    Camera small_;
    int width_, height_;
    std::vector<glm::vec3> seen_;
    std::vector<float> depth_, nearest_, open_;
};

class Texturer {
public:
    Texturer(const Mesh& mesh, const std::vector<View>& views, const std::vector<PhotoPlace>& places, const TextureSettings& settings,
             const LoadPhoto& load, const TextureProgress& progress, TexturedMesh& out)
        : mesh_(mesh), views_(views), settings_(settings), load_(load), progress_(progress), out_(out),
          count_(mesh.triangles.size()), places_(places) {}

    // Up to the places on the pages. False: they don't fit.
    bool Plan() {
        FindEdges();
        Look();
        progress_(TextureStep::kPlan, 0, 0);
        EvenOutPhotos();
        CompareColours();
        Choose();
        MakeCharts();
        EvenOutSeams();
        ColourUnseen();
        return Arrange();
    }

    // The pixels are large, and that comes from the many pieces: they need more room than their surface.
    bool Wasteful() const {
        double seen = 0;
        for (size_t t = 0; t < count_; ++t) if (label_[t] != kNone) seen += area_[t];
        return texel_ > kCoarse && texel_ > kWasted * std::sqrt(seen / Room());
    }

    void Finish() {
        out_.pages.resize(pages_);
        for (TexturePage& page : out_.pages) {
            page.size = settings_.page_size;
            page.rgba.assign((size_t)page.size * page.size * 4, 0);
        }
        Paint();
        PaintUnseen();
        for (TexturePage& page : out_.pages) FillGaps(page);
        Output();
    }

private:
    struct Chart {
        int view;                 // kNone: unseen, seen along `axis`
        int axis = 0;
        glm::vec2 low, high;      // of its positions
        float density = 0;        // positions per metre
        float scale = 1;          // texture pixels per position
        std::vector<uint32_t> triangles;
        int flat = kNone;         // all of it has this one of flats_
        Place place;
    };
    // One cell of one colour.
    struct Flat {
        glm::vec3 colour{0};
        int count = 0;
        bool hidden = false;      // transparent
        Place place;
    };
    // A vertex in a chart; vertices at a seam have several.
    struct Node {
        uint32_t vertex;
        int chart;
        glm::vec2 position;       // in the photo (pixels), or on the plane of an unseen chart (m)
        glm::vec3 correction{0};  // added to the photo's colours
    };

    Choice* First(size_t t) { return &choices_[t * kChoices]; }
    const Choice* Find(size_t t, int view) const {
        const Choice* c = &choices_[t * kChoices];
        for (int k = 0; k < used_[t]; ++k) if (c[k].view == view) return c + k;
        return nullptr;
    }
    glm::vec3 Colour(const Choice& c) const { return glm::vec3(c.colour[0], c.colour[1], c.colour[2]) * gain_[c.view]; }

    void FindEdges();
    std::vector<float> Steadiness() const;
    std::vector<float> Sharpness();
    void Look();
    void EvenOutPhotos();
    void CompareColours();
    void Choose();
    void MakeCharts();
    void EvenOutSeams();
    bool Arrange();
    void Paint();
    void PaintTriangle(uint32_t t, int view, const std::vector<glm::vec3>& seen, const Photo& photo);
    void ColourUnseen();
    void PaintUnseen();
    void FillGaps(TexturePage& page) const;
    void Output();

    glm::vec2 OnPage(uint32_t node) const {
        const Chart& chart = charts_[nodes_[node].chart];
        if (chart.flat != kNone) return (float)kCell * (glm::vec2(flats_[chart.flat].place.x, flats_[chart.flat].place.y) + 0.5f);
        return (nodes_[node].position - chart.low) * chart.scale + (float)kPad + 0.5f + (float)kCell * glm::vec2(chart.place.x, chart.place.y);
    }
    int PageOf(const Chart& chart) const { return chart.flat != kNone ? flats_[chart.flat].place.page : chart.place.page; }
    double Room() const { return 0.8 * settings_.page_size * settings_.page_size * settings_.max_pages; }

    const Mesh& mesh_;
    const std::vector<View>& views_;
    const TextureSettings& settings_;
    const LoadPhoto& load_;
    const TextureProgress& progress_;
    TexturedMesh& out_;
    const size_t count_;                   // triangles
    const std::vector<PhotoPlace>& places_;  // of the views
    std::vector<float> area_;              // of each triangle (m2)
    std::vector<Edge> edges_;              // between exactly two triangles
    std::vector<glm::uvec2> open_;         // vertices of the edges with only one: the mesh ends there
    std::vector<int> beside_;              // three per triangle: the edges to its neighbours, or kNone
    std::vector<Choice> choices_;          // kChoices per triangle
    std::vector<uint8_t> used_;            // how many of them
    std::vector<char> readable_;           // views
    std::vector<glm::vec3> gain_;          // views
    std::vector<int> label_;               // view of each triangle
    std::vector<Chart> charts_;
    std::vector<Flat> flats_;
    std::vector<Node> nodes_;
    std::vector<glm::vec3> colour_;        // of the vertices, also where no photo shows them
    std::vector<uint32_t> node_;           // three per triangle
    std::vector<uint32_t> node_start_, node_list_;          // the nodes of each vertex
    std::vector<uint32_t> triangle_start_, triangle_list_;  // the triangles of each vertex
    float texel_ = 0;
    int pages_ = 0;
};

void Texturer::FindEdges() {
    struct Half { uint64_t key; uint32_t triangle; uint32_t corner; };
    std::vector<Half> halves;
    halves.reserve(count_ * 3);
    area_.resize(count_);
    triangle_start_.assign(mesh_.vertices.size() + 1, 0);
    for (uint32_t t = 0; t < count_; ++t) {
        const glm::uvec3 v = mesh_.triangles[t];
        area_[t] = 0.5f * glm::length(glm::cross(mesh_.vertices[v.y] - mesh_.vertices[v.x], mesh_.vertices[v.z] - mesh_.vertices[v.x]));
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t a = v[k], b = v[(k + 1) % 3];
            halves.push_back({(uint64_t)std::min(a, b) << 32 | std::max(a, b), t, k});
            ++triangle_start_[a + 1];
        }
    }
    std::sort(halves.begin(), halves.end(), [](const Half& a, const Half& b) { return a.key != b.key ? a.key < b.key : a.triangle < b.triangle; });
    beside_.assign(count_ * 3, kNone);
    for (size_t i = 0, j; i < halves.size(); i = j) {
        for (j = i; j < halves.size() && halves[j].key == halves[i].key;) ++j;
        if (j - i == 1) open_.push_back({(uint32_t)(halves[i].key >> 32), (uint32_t)halves[i].key});
        if (j - i != 2) continue;
        for (size_t k = i; k < j; ++k) beside_[halves[k].triangle * 3 + halves[k].corner] = (int)edges_.size();
        edges_.push_back({halves[i].triangle, halves[i + 1].triangle, (uint32_t)(halves[i].key >> 32), (uint32_t)halves[i].key});
    }
    std::partial_sum(triangle_start_.begin(), triangle_start_.end(), triangle_start_.begin());
    triangle_list_.resize(count_ * 3);
    std::vector<uint32_t> next(triangle_start_.begin(), triangle_start_.end() - 1);
    for (uint32_t t = 0; t < count_; ++t) for (int k = 0; k < 3; ++k) triangle_list_[next[mesh_.triangles[t][k]]++] = t;
}

// How much a photo is worth by how fast the phone turned and moved while taking it, as motion smears it. 1 = held still.
std::vector<float> Texturer::Steadiness() const {
    std::vector<float> out(views_.size(), 1);
    for (int i = 0; i < (int)views_.size(); ++i) {
        const View& view = views_[i];
        if (!view.width || view.time < 0) continue;
        float speed = 0;
        int sides = 0;
        for (int j : {i - 1, i + 1}) {
            if (j < 0 || j >= (int)views_.size() || !views_[j].width || views_[j].time < 0) continue;
            const float seconds = (float)std::fabs(views_[j].time - view.time);
            if (!(seconds > 0.01f && seconds < 1)) continue;
            const glm::mat4 &a = view.camera_to_world, &b = views_[j].camera_to_world;
            const float trace = glm::dot(glm::vec3(a[0]), glm::vec3(b[0])) + glm::dot(glm::vec3(a[1]), glm::vec3(b[1])) + glm::dot(glm::vec3(a[2]), glm::vec3(b[2]));
            speed += (std::acos(glm::clamp((trace - 1) / 2, -1.0f, 1.0f)) + glm::distance(glm::vec3(a[3]), glm::vec3(b[3])) / kUsualDepth) / seconds;
            ++sides;
        }
        if (sides) speed /= sides * kFast;
        out[i] = 1 / std::sqrt(1 + speed * speed);
    }
    return out;
}

// One number per photo: how sharp it is where other photos show the same place, 1 = as sharp as the best of them. Photos
// taken one after the other can all be blurred alike, so all photos of the place count. One number, not one per
// place: where there is nothing to see, the noisiest photo would win. Photos that can't be compared keep their Steadiness.
std::vector<float> Texturer::Sharpness() {
    std::vector<float> out = Steadiness();
    const size_t every = std::max<size_t>(1, count_ / kRated);
    struct Rating { uint32_t triangle; uint16_t view; float detail, noise; };  // squared slopes of the brightness on the surface, per m2
    std::vector<Rating> ratings;
    std::vector<glm::dvec3> slopes;
    Photo photo;
    for (int v = 0; v < (int)views_.size(); ++v) {
        progress_(TextureStep::kLook, v + 1, 2 * (int)views_.size());
        const View& view = views_[v];
        if (view.width <= 0 || view.height <= 0) continue;
        if (!load_(v, kLookShrink, photo) || photo.width <= 0 || photo.height <= 0) continue;
        const float noise = kNoise * std::max(1.0f, SumSlopes(photo, slopes) / kGrain);
        const Sight sight(mesh_, view, places_[v]);
        const glm::vec2 look((float)photo.width / view.width, (float)photo.height / view.height);
        for (size_t t = 0; t < count_; t += every) {
            glm::vec3 p[4];
            const float cosine = sight.Corners(mesh_.triangles[t], p);
            if (!(cosine > kNotFlat) || !sight.Shows(p, cosine) || sight.Covered(p, cosine)) continue;
            const glm::vec2 on = (places_[v].At(p[3]) + 0.5f) * look;
            const int x = ToInt(on.x, 0, photo.width - 1), y = ToInt(on.y, 0, photo.height - 1), n = std::max(1, (int)(kWindow * look.x));
            const int x0 = std::max(0, x - n), x1 = std::min(photo.width, x + n + 1), y0 = std::max(0, y - n), y1 = std::min(photo.height, y + n + 1);
            const auto sum = [&](int x, int y) { return slopes[(size_t)y * (photo.width + 1) + x]; };
            const glm::dvec3 m = (sum(x1, y1) - sum(x0, y1) - sum(x1, y0) + sum(x0, y0)) / ((x1 - x0) * (double)(y1 - y0));
            const float per = view.camera.fx * look.x / p[3].z * cosine;  // pixels per metre
            // a photo smeared in one direction keeps the slopes across it: both directions count
            ratings.push_back({(uint32_t)t, (uint16_t)v, 2 * (float)std::sqrt(std::max(0.0, m.x * m.y - m.z * m.z)) * per * per, noise * noise * per * per});
        }
    }
    std::stable_sort(ratings.begin(), ratings.end(), [](const Rating& a, const Rating& b) { return a.triangle < b.triangle; });
    std::vector<std::vector<std::pair<float, float>>> says(views_.size());  // how sharp, weight
    for (size_t i = 0, j; i < ratings.size(); i = j) {
        for (j = i; j < ratings.size() && ratings[j].triangle == ratings[i].triangle;) ++j;
        if (j - i < 3) continue;
        const auto nearly = ratings.begin() + j - 2;  // the second best: one photo alone may be wrong
        std::nth_element(ratings.begin() + i, nearly, ratings.begin() + j, [](const Rating& a, const Rating& b) { return a.detail < b.detail; });
        const Rating best = *nearly;
        const float weight = area_[best.triangle] * (1 - best.noise / best.detail);
        if (weight > 0) for (size_t k = i; k < j; ++k) says[ratings[k].view].emplace_back(std::min(1.0f, ratings[k].detail / best.detail), weight);
    }
    for (size_t v = 0; v < views_.size(); ++v) {
        if (says[v].size() < kPlaces) continue;
        std::sort(says[v].begin(), says[v].end());
        float sum = 0, half = 0;
        for (const auto& s : says[v]) sum += s.second;
        for (const auto& s : says[v]) if ((half += s.second) >= sum / 2) { out[v] = std::max(0.1f, s.first); break; }
    }
    return out;
}

// Which photos show which triangles, how well, and in which colour.
void Texturer::Look() {
    choices_.resize(count_ * kChoices);
    used_.assign(count_, 0);
    readable_.assign(views_.size(), 0);
    const std::vector<float> sharp = Sharpness();
    Photo photo;
    for (int v = 0; v < (int)views_.size(); ++v) {
        progress_(TextureStep::kLook, (int)views_.size() + v + 1, 2 * (int)views_.size());
        const View& view = views_[v];
        if (view.width <= 0 || view.height <= 0) continue;
        if (!load_(v, kLookShrink, photo) || photo.width <= 0 || photo.height <= 0) continue;
        readable_[v] = 1;
        const PhotoPlace& place = places_[v];
        Sight sight(mesh_, view, place);
        sight.FindNearest();
        sight.FindOpen(open_);
        const glm::vec2 look((float)photo.width / view.width, (float)photo.height / view.height);

        for (size_t t = 0; t < count_; ++t) {
            glm::vec3 p[4];
            const float cosine = sight.Corners(mesh_.triangles[t], p);
            if (!(cosine > kSteepest) || !sight.Shows(p, cosine)) continue;
            const float whole = sight.ShowsAll(p, cosine) ? 1 : kPartHidden, clear = sight.Covered(p, cosine) ? 0.25f : 1.0f;
            const float far = p[3].z / kFarDepth;
            Choice choice;
            choice.view = (uint16_t)v;
            choice.doubtful = sight.MaybeCovered(p, cosine);
            choice.quality = cosine * cosine / (1 + far * far) * sharp[v] * sharp[v] * clear * whole;
            Choice* list = First(t);
            Choice* to = list + used_[t];
            if (used_[t] == kChoices) {
                to = std::min_element(list, list + kChoices, [](const Choice& a, const Choice& b) { return a.quality < b.quality; });
                if (!(choice.quality > to->quality)) continue;
            } else {
                ++used_[t];
            }
            glm::vec3 colour(0);
            for (int k = 0; k < 4; ++k) {
                const glm::vec3 q = k < 3 ? (p[k] + p[3]) * 0.5f : p[3];
                const glm::vec2 on = (place.At(q) + 0.5f) * look - 0.5f;
                colour += Sample(photo, on.x, on.y) * 0.25f;
            }
            for (int k = 0; k < 3; ++k) choice.colour[k] = ToByte(colour[k]);
            *to = choice;
        }
    }
    for (size_t t = 0; t < count_; ++t)
        std::sort(First(t), First(t) + used_[t], [](const Choice& a, const Choice& b) { return a.view < b.view; });
}

// The phone changes its exposure and white balance all the time. One factor per photo and colour makes them agree
// where they show the same place.
void Texturer::EvenOutPhotos() {
    gain_.resize(views_.size());
    for (size_t v = 0; v < views_.size(); ++v) gain_[v] = views_[v].gain;
    for (int channel = 0; channel < 3; ++channel) {
        std::vector<float> change(views_.size(), 0);
        const auto known = [&](const Choice& c) { return c.colour[channel] > 12 && c.colour[channel] < 245; };
        for (int round = 0; round < 60; ++round) {
            std::vector<double> sum(views_.size(), 0), weight(views_.size(), 0);
            for (size_t t = 0; t < count_; ++t) {
                const Choice* list = First(t);
                double mean = 0, all = 0;
                float value[kChoices];
                for (int k = 0; k < used_[t]; ++k) {
                    if (!known(list[k])) continue;
                    value[k] = std::log(list[k].colour[channel] * gain_[list[k].view][channel]);
                    mean += list[k].quality * (value[k] + change[list[k].view]);
                    all += list[k].quality;
                }
                if (!(all > 0)) continue;
                mean /= all;
                for (int k = 0; k < used_[t]; ++k) {
                    if (!known(list[k])) continue;
                    const double off = mean - value[k];
                    const double w = area_[t] * list[k].quality / (1 + 100 * (off - change[list[k].view]) * (off - change[list[k].view]));
                    sum[list[k].view] += w * off;
                    weight[list[k].view] += w;
                }
            }
            double drift = 0, total = 0;
            for (size_t v = 0; v < views_.size(); ++v) {
                if (weight[v] > 0) change[v] = glm::clamp((float)(sum[v] / weight[v]), -0.7f, 0.7f);
                drift += weight[v] > 0 ? change[v] : 0;
                total += weight[v] > 0;
            }
            for (float& c : change) c -= total > 0 ? (float)(drift / total) : 0;  // the model looks like the usual photo
        }
        for (size_t v = 0; v < views_.size(); ++v) gain_[v][channel] *= std::exp(change[v]);
    }
}

// Something moved, stood in the way or reflected: photos that show another colour than most count less. What most show is
// decided mainly by the photos that nothing missing in the mesh can cover.
void Texturer::CompareColours() {
    std::vector<std::pair<float, float>> values;
    for (size_t t = 0; t < count_; ++t) {
        if (used_[t] < 3) continue;
        Choice* list = First(t);
        glm::vec3 usual;
        for (int channel = 0; channel < 3; ++channel) {
            values.clear();
            float all = 0;
            for (int k = 0; k < used_[t]; ++k) {
                values.emplace_back(Colour(list[k])[channel], list[k].quality * (list[k].doubtful ? kDoubt : 1));
                all += values.back().second;
            }
            std::sort(values.begin(), values.end());
            float sum = 0;
            for (const auto& value : values) if ((sum += value.second) >= all / 2) { usual[channel] = value.first; break; }
        }
        for (int k = 0; k < used_[t]; ++k) {
            const glm::vec3 d = glm::abs(Colour(list[k]) - usual);
            const float off = std::max({d.x, d.y, d.z}) / kAgree;
            list[k].quality /= 1 + off * off;
        }
    }
}

// One photo per triangle: the least sum of (area x how bad the photo is) and (length of the seams x kSeamCost). In every
// round the triangles are covered with trees; for those the best choice is computed exactly while the rest stays.
void Texturer::Choose() {
    label_.assign(count_, kNone);
    std::vector<int> chosen(count_, 0);  // index into its choices
    for (size_t t = 0; t < count_; ++t) {
        const Choice* list = First(t);
        for (int k = 1; k < used_[t]; ++k) if (list[k].quality > list[chosen[t]].quality) chosen[t] = k;
        if (used_[t]) label_[t] = list[chosen[t]].view;
    }
    std::vector<float> seam(edges_.size());
    for (size_t e = 0; e < edges_.size(); ++e)
        seam[e] = kSeamCost * glm::distance(mesh_.vertices[edges_[e].from], mesh_.vertices[edges_[e].to]);

    std::mt19937 random(1);
    std::vector<uint32_t> roots(count_), order, front;
    std::iota(roots.begin(), roots.end(), 0);
    std::vector<int> parent(count_);  // the edge to it, or one of these
    const int kOpen = -3, kFixed = -2, kRoot = -1;
    std::vector<float> cost(count_ * kChoices);
    std::vector<uint8_t> best(count_);
    const auto other = [&](int edge, uint32_t t) { return edges_[edge].a == t ? edges_[edge].b : edges_[edge].a; };
    for (int round = 0; round < kRounds; ++round) {
        std::fill(parent.begin(), parent.end(), kOpen);
        std::shuffle(roots.begin(), roots.end(), random);
        order.clear();
        for (uint32_t root : roots) {
            if (parent[root] != kOpen || !used_[root]) continue;
            front.assign(1, root);
            while (!front.empty()) {
                std::swap(front[random() % front.size()], front.back());
                const uint32_t t = front.back();
                front.pop_back();
                if (parent[t] != kOpen) continue;
                int links = 0, link = kRoot;  // to the trees so far; more than one would close a circle
                for (int k = 0; k < 3; ++k) {
                    const int e = beside_[t * 3 + k];
                    if (e != kNone && parent[other(e, t)] >= kRoot) ++links, link = e;
                }
                if (links != (t == root ? 0 : 1)) { parent[t] = kFixed; continue; }
                parent[t] = link;
                order.push_back(t);
                for (int k = 0; k < 3; ++k) {
                    const int e = beside_[t * 3 + k];
                    if (e != kNone && parent[other(e, t)] == kOpen && used_[other(e, t)]) front.push_back(other(e, t));
                }
            }
        }
        // from the leaves to the roots: the least cost of the tree below, for every photo
        for (size_t i = order.size(); i-- > 0;) {
            const uint32_t t = order[i];
            const Choice* list = First(t);
            float* sum = &cost[t * kChoices];
            for (int k = 0; k < used_[t]; ++k) sum[k] = area_[t] * (1 - list[k].quality);
            for (int side = 0; side < 3; ++side) {
                const int e = beside_[t * 3 + side];
                if (e == kNone || e == parent[t]) continue;
                const uint32_t n = other(e, t);
                if (!used_[n]) continue;
                if (parent[n] == e) {
                    const float* below = &cost[n * kChoices];
                    const float change = below[best[n]] + seam[e];
                    for (int k = 0, j = 0; k < used_[t]; ++k) {  // both lists are sorted by photo
                        while (j < used_[n] && First(n)[j].view < list[k].view) ++j;
                        sum[k] += j < used_[n] && First(n)[j].view == list[k].view ? std::min(change, below[j]) : change;
                    }
                } else {
                    for (int k = 0; k < used_[t]; ++k) if (list[k].view != label_[n]) sum[k] += seam[e];
                }
            }
            best[t] = (uint8_t)(std::min_element(sum, sum + used_[t]) - sum);
        }
        size_t changed = 0;
        for (uint32_t t : order) {
            int k = best[t];
            if (parent[t] != kRoot) {
                const int view = label_[other(parent[t], t)];
                for (int j = 0; j < used_[t]; ++j)
                    if (First(t)[j].view == view && cost[t * kChoices + j] < cost[t * kChoices + k] + seam[parent[t]]) k = j;
            }
            changed += First(t)[k].view != label_[t];
            label_[t] = First(t)[k].view;
        }
        if (changed < count_ / 10000) break;
    }
}

// Neighbours with the same photo are one piece of texture. The rest is cut by the direction it faces.
void Texturer::MakeCharts() {
    std::vector<int> group(count_);
    for (size_t t = 0; t < count_; ++t) {
        group[t] = label_[t];
        if (label_[t] != kNone) continue;
        const glm::uvec3 i = mesh_.triangles[t];
        const glm::vec3 n = glm::cross(mesh_.vertices[i.y] - mesh_.vertices[i.x], mesh_.vertices[i.z] - mesh_.vertices[i.x]);
        const glm::vec3 size = glm::abs(n);
        const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
        group[t] = -2 - axis - (n[axis] < 0 ? 3 : 0);
    }
    std::vector<char> done(count_, 0);
    std::vector<uint32_t> own(mesh_.vertices.size());  // node of a vertex in the current chart
    std::vector<int> owner(mesh_.vertices.size(), kNone);
    node_.resize(count_ * 3);
    for (uint32_t start = 0; start < count_; ++start) {
        if (done[start]) continue;
        const int index = (int)charts_.size();
        charts_.emplace_back();
        Chart& chart = charts_.back();
        chart.view = label_[start];
        chart.axis = chart.view == kNone ? (-2 - group[start]) % 3 : 0;
        chart.triangles.push_back(start);
        done[start] = 1;
        for (size_t i = 0; i < chart.triangles.size(); ++i)
            for (int k = 0; k < 3; ++k) {
                const int e = beside_[chart.triangles[i] * 3 + k];
                if (e == kNone) continue;
                for (uint32_t n : {edges_[e].a, edges_[e].b})
                    if (!done[n] && group[n] == group[start]) done[n] = 1, chart.triangles.push_back(n);
            }

        chart.low = glm::vec2(1e9f);
        chart.high = glm::vec2(-1e9f);
        const PhotoPlace* view = chart.view == kNone ? nullptr : &places_[chart.view];
        double surface = 0, flat = 0;
        for (uint32_t t : chart.triangles) {
            glm::vec2 p[3];
            for (int k = 0; k < 3; ++k) {
                const uint32_t v = mesh_.triangles[t][k];
                if (owner[v] != index) {
                    owner[v] = index;
                    own[v] = (uint32_t)nodes_.size();
                    Node node{v, index};
                    const glm::vec3 at = mesh_.vertices[v];
                    if (view) {
                        node.position = view->At(glm::vec3(view->to_camera * glm::vec4(at, 1.0f)));
                    } else {
                        node.position = glm::vec2(at[(chart.axis + 1) % 3], at[(chart.axis + 2) % 3]);
                    }
                    chart.low = glm::min(chart.low, node.position);
                    chart.high = glm::max(chart.high, node.position);
                    nodes_.push_back(node);
                }
                node_[t * 3 + k] = own[v];
                p[k] = nodes_[own[v]].position;
            }
            surface += area_[t];
            flat += 0.5 * std::fabs((p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x));
        }
        if (view) chart.low = glm::floor(chart.low);  // at full size the pixels of the photo and the page coincide
        chart.density = surface > 0 ? (float)std::sqrt(flat / surface) : 1;
    }

    node_start_.assign(mesh_.vertices.size() + 1, 0);
    for (const Node& node : nodes_) ++node_start_[node.vertex + 1];
    std::partial_sum(node_start_.begin(), node_start_.end(), node_start_.begin());
    node_list_.resize(nodes_.size());
    std::vector<uint32_t> next(node_start_.begin(), node_start_.end() - 1);
    for (uint32_t i = 0; i < nodes_.size(); ++i) node_list_[next[nodes_[i].vertex]++] = i;
}

// What is left of the colour differences: a correction for every vertex of every piece. At a seam both sides become equal,
// within a piece it changes slowly. Both photos usually show the triangles at the seam, so the same places are compared.
void Texturer::EvenOutSeams() {
    struct Link { uint32_t a, b; float weight; glm::vec3 difference; };  // correction[a] - correction[b] should be this
    std::vector<Link> links;
    const auto node_of = [&](uint32_t triangle, uint32_t vertex) {
        for (int k = 0; k < 3; ++k) if (mesh_.triangles[triangle][k] == vertex) return node_[triangle * 3 + k];
        return node_[triangle * 3];
    };
    for (const Edge& e : edges_) {
        if (label_[e.a] == kNone || label_[e.b] == kNone) continue;
        const float length = glm::distance(mesh_.vertices[e.from], mesh_.vertices[e.to]);
        const uint32_t from_a = node_of(e.a, e.from), to_a = node_of(e.a, e.to);
        links.push_back({from_a, to_a, kStiff, glm::vec3(0)});
        if (nodes_[from_a].chart == nodes_[node_of(e.b, e.from)].chart) continue;
        glm::vec3 sum(0);
        float weight = 0;
        for (uint32_t t : {e.a, e.b}) {
            const Choice *a = Find(t, label_[e.a]), *b = Find(t, label_[e.b]);
            if (a && b) sum += (Colour(*b) - Colour(*a)) * area_[t], weight += area_[t];
        }
        float trust = 1;
        if (weight > 0) {
            sum /= weight;
        } else {  // different places, but close together
            sum = Colour(*Find(e.b, label_[e.b])) - Colour(*Find(e.a, label_[e.a]));
            trust = 0.1f;
        }
        trust *= std::min(1.0f, length / 0.01f);
        trust /= 1 + glm::dot(sum, sum) / (kSameColour * kSameColour);  // one of them shows something else there
        links.push_back({from_a, node_of(e.b, e.from), trust, sum});
        links.push_back({to_a, node_of(e.b, e.to), trust, sum});
    }

    // least squares with conjugate gradients
    const size_t n = nodes_.size();
    const float hold = 1e-4f;
    std::vector<glm::vec3> x(n, glm::vec3(0)), r(n, glm::vec3(0)), p, ap(n), z(n);
    std::vector<float> diagonal(n, hold);
    for (const Link& l : links) {
        r[l.a] += l.weight * l.difference;
        r[l.b] -= l.weight * l.difference;
        diagonal[l.a] += l.weight;
        diagonal[l.b] += l.weight;
    }
    const auto dot = [n](const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
        glm::dvec3 sum(0);
        for (size_t i = 0; i < n; ++i) sum += glm::dvec3(a[i] * b[i]);
        return sum;
    };
    for (size_t i = 0; i < n; ++i) z[i] = r[i] / diagonal[i];
    p = z;
    glm::dvec3 rz = dot(r, z);
    const glm::dvec3 start = rz;
    for (int round = 0; round < 1000; ++round) {
        for (size_t i = 0; i < n; ++i) ap[i] = hold * p[i];
        for (const Link& l : links) {
            const glm::vec3 d = l.weight * (p[l.a] - p[l.b]);
            ap[l.a] += d;
            ap[l.b] -= d;
        }
        const glm::dvec3 pap = dot(p, ap);
        glm::vec3 alpha(0), beta(0);
        for (int c = 0; c < 3; ++c) if (pap[c] > 0) alpha[c] = (float)(rz[c] / pap[c]);
        for (size_t i = 0; i < n; ++i) {
            x[i] += alpha * p[i];
            r[i] -= alpha * ap[i];
            z[i] = r[i] / diagonal[i];
        }
        const glm::dvec3 now = dot(r, z);
        bool done = true;
        for (int c = 0; c < 3; ++c) {
            if (rz[c] > 0) beta[c] = (float)(now[c] / rz[c]);
            done = done && !(now[c] > 1e-8 * start[c]);
        }
        rz = now;
        if (done) break;
        for (size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
    }
    for (size_t i = 0; i < n; ++i) for (int c = 0; c < 3; ++c) nodes_[i].correction[c] = std::isfinite(x[i][c]) ? glm::clamp(x[i][c], -80.0f, 80.0f) : 0;
}

// Places the pieces on the pages, as large as they fit. There can be tens of thousands of specks: those that would be only
// a few pixels large share cells of one colour, and what is hidden needs only one cell.
bool Texturer::Arrange() {
    const int side = settings_.page_size / kCell;
    const double room = Room();
    std::vector<Shape> shapes;
    std::vector<size_t> owner;  // of the shape: a chart, or charts_.size() + a flat
    std::vector<Place> places;
    std::map<std::array<int, 3>, int> flats;
    const auto shape = [&](const Chart& chart, Shape& out) {
        const glm::vec2 size = (chart.high - chart.low) * chart.scale;
        out.width = (ToInt(std::ceil(size.x), 0, settings_.page_size) + 1 + 2 * kPad + kCell - 1) / kCell;
        out.height = (ToInt(std::ceil(size.y), 0, settings_.page_size) + 1 + 2 * kPad + kCell - 1) / kCell;
        out.used.assign((size_t)out.width * out.height, 0);
        const int width = out.width * kCell, height = out.height * kCell;
        size_t cells = 0;
        for (uint32_t t : chart.triangles) {
            glm::vec2 p[3];
            for (int k = 0; k < 3; ++k) p[k] = (nodes_[node_[t * 3 + k]].position - chart.low) * chart.scale + (float)kPad + 0.5f;
            const auto use = [&](int x, int y) {
                uint8_t& cell = out.used[(size_t)(y / kCell) * out.width + x / kCell];
                cells += !cell;
                cell = 1;
            };
            Draw(p, kPad, width, height, [&](int x, int y, const glm::vec3&) { use(x, y); });
            for (const glm::vec2& corner : p)  // so that slivers have a place too
                for (int y = -kPad; y <= kPad; ++y) for (int x = -kPad; x <= kPad; ++x)
                    use(glm::clamp(ToInt(corner.x, 0, width - 1) + x, 0, width - 1), glm::clamp(ToInt(corner.y, 0, height - 1) + y, 0, height - 1));
        }
        return cells;
    };
    texel_ = settings_.finest;
    int step = kFlatStep;
    for (int attempt = 0; attempt < 200; ++attempt) {
        double needed = 0;
        size_t count = 0;
        owner.clear();
        flats.clear();
        flats_.clear();
        const auto next_shape = [&](size_t of) -> Shape& {
            owner.push_back(of);
            if (shapes.size() < ++count) shapes.emplace_back();
            return shapes[count - 1];
        };
        for (size_t i = 0; i < charts_.size(); ++i) {
            Chart& chart = charts_[i];
            chart.flat = kNone;
            chart.scale = chart.view == kNone ? 1 / std::max(kUnseenTexel, kUnseenCoarser * texel_) : std::min(1.0f, 1 / (texel_ * std::max(chart.density, 1e-6f)));
            // a piece never gets wider than a page
            const glm::vec2 size = chart.high - chart.low;
            chart.scale = std::min(chart.scale, (settings_.page_size - 2 * kPad - 2 * kCell) / std::max({size.x, size.y, 1e-6f}));
            const bool hide = settings_.hide_unseen && chart.view == kNone;
            if (hide || std::max(size.x, size.y) * chart.scale <= 2 * kCell - 1 - 2 * kPad) {
                glm::vec3 mean(0);
                for (uint32_t t : chart.triangles) for (int k = 0; k < 3; ++k) mean += colour_[mesh_.triangles[t][k]] / (3.0f * chart.triangles.size());
                const std::array<int, 3> like = {ToByte(mean.x) / step, ToByte(mean.y) / step, ToByte(mean.z) / step};
                const auto found = flats.emplace(hide ? std::array<int, 3>{-1, -1, -1} : like, (int)flats_.size());
                if (found.second) flats_.emplace_back();
                chart.flat = found.first->second;
                flats_[chart.flat].hidden = hide;
                flats_[chart.flat].colour += mean;
                ++flats_[chart.flat].count;
            } else {
                needed += (double)shape(chart, next_shape(i)) * kCell * kCell;
            }
        }
        for (size_t i = 0; i < flats_.size(); ++i) next_shape(charts_.size() + i) = {1, 1, {1}};
        needed += (double)flats_.size() * kCell * kCell;
        shapes.resize(count);
        if (needed > room) {
            if ((double)flats_.size() * kCell * kCell > room / 2) step *= 2;
            texel_ *= std::max(1.02f, (float)std::sqrt(needed / room));
            continue;
        }
        if (Pack(shapes, side, settings_.max_pages, places)) {
            pages_ = 0;
            for (size_t i = 0; i < places.size(); ++i) {
                (owner[i] < charts_.size() ? charts_[owner[i]].place : flats_[owner[i] - charts_.size()].place) = places[i];
                pages_ = std::max(pages_, places[i].page + 1);
            }
            for (Flat& flat : flats_) flat.colour /= (float)flat.count;
            return true;
        }
        texel_ *= 1.02f;
    }
    return false;
}

// One photo's part of a triangle. At a corner on a seam the photos around it share the colour, so across the triangle one
// fades into the other. The page holds the mean so far; alpha: 0 nothing, 1..127 beside a triangle, 128..255 in one.
void Texturer::PaintTriangle(uint32_t t, int view, const std::vector<glm::vec3>& seen, const Photo& photo) {
    const glm::uvec3 v = mesh_.triangles[t];
    const int chart = nodes_[node_[t * 3]].chart;
    if (charts_[chart].flat != kNone) return;
    const PhotoPlace& from = places_[view];

    // the photos that share this triangle, and how much of each corner they get
    const int kMost = 8;
    int others[kMost], shared = 1;
    glm::vec3 part[kMost];
    others[0] = label_[t];
    part[0] = glm::vec3(1);
    float longest = 0;
    for (int k = 0; k < 3; ++k) longest = std::max(longest, glm::distance(mesh_.vertices[v[k]], mesh_.vertices[v[(k + 1) % 3]]));
    if (longest < kFadeEdge) {
        part[0] = glm::vec3(0);
        for (int k = 0; k < 3; ++k)
            for (uint32_t i = triangle_start_[v[k]]; i < triangle_start_[v[k] + 1]; ++i) {
                const int label = label_[triangle_list_[i]];
                if (label == kNone) continue;
                int j = 0;
                while (j < shared && others[j] != label) ++j;
                if (j == shared) {
                    if (shared == kMost || !Find(t, label)) continue;
                    others[shared] = label;
                    part[shared++] = glm::vec3(0);
                }
                part[j][k] += 1;
            }
        for (int k = 0; k < 3; ++k) {
            float sum = 0;
            for (int j = 0; j < shared; ++j) sum += part[j][k];
            for (int j = 0; j < shared; ++j) part[j][k] /= sum;
        }
    }
    int own = 0;
    while (own < shared && others[own] != view) ++own;
    if (own == shared) return;

    // this photo's correction at the corners; where it has none, that of the other corners
    glm::vec3 corners[3], mean(0);
    bool known[3] = {};
    int sum = 0;
    for (int k = 0; k < 3; ++k) {
        for (uint32_t i = node_start_[v[k]]; i < node_start_[v[k] + 1] && !known[k]; ++i) {
            const Node& node = nodes_[node_list_[i]];
            if (charts_[node.chart].view != view || (view == label_[t] && node.chart != chart)) continue;
            corners[k] = node.correction;
            known[k] = true;
        }
        if (known[k]) mean += corners[k], ++sum;
    }
    for (int k = 0; k < 3; ++k) if (!known[k]) corners[k] = mean / (float)std::max(sum, 1);

    glm::vec2 p[3];
    for (int k = 0; k < 3; ++k) p[k] = OnPage(node_[t * 3 + k]);
    TexturePage& page = out_.pages[charts_[chart].place.page];
    const int samples = ToInt(std::ceil(1 / charts_[chart].scale - 0.01f), 1, 8);
    const glm::vec3 a = seen[v.x], b = seen[v.y], c = seen[v.z];
    // Beside a triangle thin as a needle the weights get huge, and the place far away: then the nearest one in it.
    const auto project = [&](const glm::vec3& w) {
        const glm::vec3 in = glm::clamp(w, 0.0f, 1.0f), on = std::max({-w.x, -w.y, -w.z}) < 1 ? w : in / (in.x + in.y + in.z);
        return from.At(a * on.x + b * on.y + c * on.z);
    };
    // the way in the photo from one texture pixel to the next, for the mean over its area
    const glm::vec2 e1 = p[1] - p[0], e2 = p[2] - p[0];
    const float area = e1.x * e2.y - e1.y * e2.x;
    const glm::vec3 step_x(-(e2.y - e1.y) / area, e2.y / area, -e1.y / area), step_y((e2.x - e1.x) / area, -e2.x / area, e1.x / area);
    Draw(p, 1.0f, page.size, page.size, [&](int x, int y, const glm::vec3& w) {
        const bool inside = std::min({w.x, w.y, w.z}) >= -1e-5f;
        uint8_t* pixel = &page.rgba[((size_t)y * page.size + x) * 4];
        if (!inside && pixel[3] >= 128) return;
        glm::vec3 in = glm::clamp(w, 0.0f, 1.0f);
        in /= in.x + in.y + in.z;  // also beside the triangle
        // steeper than linear, so that two photos are mixed only close to the seam
        float weight = 0, all = 0;
        for (int j = 0; j < shared; ++j) {
            const float s = std::pow(std::max(0.0f, glm::dot(part[j], in)), 3.0f);
            all += s;
            if (j == own) weight = s;
        }
        if (!(weight > 0.004f * all)) return;
        weight /= all;
        const glm::vec2 middle = project(w);
        glm::vec3 colour(0);
        if (samples == 1) {
            colour = Sample(photo, middle.x, middle.y);
        } else {
            const glm::vec2 right = project(w + step_x) - middle, down = project(w + step_y) - middle;
            for (int i = 0; i < samples; ++i) for (int j = 0; j < samples; ++j) {
                const glm::vec2 q = middle + ((i + 0.5f) / samples - 0.5f) * right + ((j + 0.5f) / samples - 0.5f) * down;
                colour += Sample(photo, q.x, q.y);
            }
            colour /= (float)(samples * samples);
        }
        colour = glm::clamp(colour * gain_[view] + corners[0] * in.x + corners[1] * in.y + corners[2] * in.z, 0.0f, 255.0f);
        const int base = inside ? 128 : 0;
        const float before = pixel[3] > base ? (pixel[3] - base) / 127.0f : 0;
        const float share = weight / (before + weight);
        for (int k = 0; k < 3; ++k) pixel[k] = ToByte(pixel[k] * (1 - share) + colour[k] * share);
        pixel[3] = (uint8_t)(base + ToInt((before + weight) * 127 + 0.5f, 1, 127));
    });
}

void Texturer::Paint() {
    // the photos each triangle needs: its own and those of the triangles that touch it
    std::vector<std::vector<uint32_t>> work(views_.size());
    std::vector<int> needed;
    for (uint32_t t = 0; t < count_; ++t) {
        if (label_[t] == kNone) continue;
        needed.assign(1, label_[t]);
        for (int k = 0; k < 3; ++k) {
            const uint32_t v = mesh_.triangles[t][k];
            for (uint32_t i = triangle_start_[v]; i < triangle_start_[v + 1]; ++i) {
                const int label = label_[triangle_list_[i]];
                if (label != kNone && std::find(needed.begin(), needed.end(), label) == needed.end() && Find(t, label)) needed.push_back(label);
            }
        }
        for (int view : needed) work[view].push_back(t);
    }
    int count = 0, done = 0;
    for (const auto& list : work) count += !list.empty();
    std::vector<glm::vec3> seen(mesh_.vertices.size());
    Photo photo;
    for (int v = 0; v < (int)views_.size(); ++v) {
        if (work[v].empty()) continue;
        progress_(TextureStep::kPaint, ++done, count);
        if (!load_(v, 1, photo) || photo.width != views_[v].width || photo.height != views_[v].height) continue;
        ++out_.views_used;
        const glm::mat4& to_camera = places_[v].to_camera;
        for (uint32_t t : work[v]) for (int k = 0; k < 3; ++k) {
            const uint32_t i = mesh_.triangles[t][k];
            seen[i] = glm::vec3(to_camera * glm::vec4(mesh_.vertices[i], 1.0f));
        }
        for (uint32_t t : work[v]) PaintTriangle(t, v, seen, photo);
        std::vector<uint32_t>().swap(work[v]);
    }
}

// What no photo shows gets the colours around it, spread over the surface.
void Texturer::ColourUnseen() {
    const size_t n = mesh_.vertices.size();
    std::vector<glm::vec3>& colour = colour_;
    colour.assign(n, glm::vec3(0));
    std::vector<float> weight(n, 0);
    glm::dvec3 all(0);
    double sum = 0;
    for (size_t t = 0; t < count_; ++t) {
        if (label_[t] == kNone) continue;
        glm::vec3 own = Colour(*Find(t, label_[t]));
        for (int k = 0; k < 3; ++k) own += nodes_[node_[t * 3 + k]].correction / 3.0f;
        for (int k = 0; k < 3; ++k) {
            colour[mesh_.triangles[t][k]] += own * area_[t];
            weight[mesh_.triangles[t][k]] += area_[t];
        }
        all += glm::dvec3(own) * (double)area_[t];
        sum += area_[t];
    }
    const glm::vec3 usual = sum > 0 ? glm::vec3(all / sum) : glm::vec3(128);
    std::vector<char> known(n, 0);
    std::vector<uint32_t> layer, next, filled;
    for (uint32_t v = 0; v < n; ++v) if (weight[v] > 0) {
        colour[v] /= weight[v];
        known[v] = 1;
        layer.push_back(v);
    }
    const auto around = [&](uint32_t v, const auto& f) {
        for (uint32_t i = triangle_start_[v]; i < triangle_start_[v + 1]; ++i)
            for (int k = 0; k < 3; ++k) if (mesh_.triangles[triangle_list_[i]][k] != v) f(mesh_.triangles[triangle_list_[i]][k]);
    };
    while (!layer.empty()) {
        next.clear();
        for (uint32_t v : layer) around(v, [&](uint32_t o) { if (!known[o]) known[o] = 2, next.push_back(o); });
        for (uint32_t v : next) {  // from the layers before only
            glm::vec3 mean(0);
            float count = 0;
            around(v, [&](uint32_t o) { if (known[o] == 1) mean += colour[o], ++count; });
            colour[v] = mean / std::max(count, 1.0f);
        }
        for (uint32_t v : next) known[v] = 1;
        filled.insert(filled.end(), next.begin(), next.end());
        layer.swap(next);
    }
    for (int round = 0; round < 20; ++round)
        for (uint32_t v : filled) {
            glm::vec3 mean(0);
            float count = 0;
            around(v, [&](uint32_t o) { mean += colour[o]; ++count; });
            colour[v] = mean / std::max(count, 1.0f);
        }
    // pieces that touch nothing seen: like the nearest place that is
    std::vector<uint32_t> seen;
    for (uint32_t v = 0; v < n; ++v) if (weight[v] > 0) seen.push_back(v);
    const size_t skip = seen.size() / 5000 + 1;
    for (const Chart& chart : charts_) {
        if (chart.view != kNone || known[mesh_.triangles[chart.triangles[0]].x]) continue;
        const glm::vec3 at = mesh_.vertices[mesh_.triangles[chart.triangles[0]].x];
        glm::vec3 best = usual;
        float nearest = 1e30f;
        for (size_t i = 0; i < seen.size(); i += skip) {
            const glm::vec3 d = mesh_.vertices[seen[i]] - at;
            if (glm::dot(d, d) < nearest) nearest = glm::dot(d, d), best = colour[seen[i]];
        }
        for (uint32_t t : chart.triangles) for (int k = 0; k < 3; ++k) if (!known[mesh_.triangles[t][k]]) colour[mesh_.triangles[t][k]] = best;
    }
}

void Texturer::PaintUnseen() {
    for (const Flat& flat : flats_) {
        TexturePage& page = out_.pages[flat.place.page];
        for (int y = 0; y < kCell; ++y) for (int x = 0; x < kCell; ++x) {
            uint8_t* pixel = &page.rgba[((size_t)(flat.place.y * kCell + y) * page.size + flat.place.x * kCell + x) * 4];
            for (int k = 0; k < 3; ++k) pixel[k] = ToByte(flat.colour[k]);
            pixel[3] = 255;
        }
    }
    for (const Chart& chart : charts_) {
        if (chart.flat != kNone) continue;
        TexturePage& page = out_.pages[chart.place.page];
        for (uint32_t t : chart.triangles) {
            glm::vec2 p[3];
            glm::vec3 c[3];
            for (int k = 0; k < 3; ++k) p[k] = OnPage(node_[t * 3 + k]), c[k] = colour_[mesh_.triangles[t][k]];
            const auto put = [&](int x, int y, const glm::vec3& w, bool inside) {
                const glm::vec3 in = glm::clamp(w, 0.0f, 1.0f);
                uint8_t* pixel = &page.rgba[((size_t)y * page.size + x) * 4];
                if (pixel[3] >= (inside ? 128 : 1)) return;  // also fills in for a photo that could not be read any more
                const glm::vec3 value = (c[0] * in.x + c[1] * in.y + c[2] * in.z) / (in.x + in.y + in.z);
                for (int k = 0; k < 3; ++k) pixel[k] = ToByte(value[k]);
                pixel[3] = inside ? 255 : 127;
            };
            Draw(p, 1.0f, page.size, page.size, [&](int x, int y, const glm::vec3& w) { put(x, y, w, std::min({w.x, w.y, w.z}) >= -1e-5f); });
            for (int k = 0; k < 3; ++k) {  // a sliver may contain no pixel at all; what a photo painted there stays
                glm::vec3 w(0);
                w[k] = 1;
                put(ToInt(p[k].x, 0, page.size - 1), ToInt(p[k].y, 0, page.size - 1), w, false);
            }
        }
    }
}

// Fills the space between the pieces with the colours around it: smaller versions of the page, made for the display,
// mix neighbouring pixels.
void Texturer::FillGaps(TexturePage& page) const {
    struct Level { int size; std::vector<uint8_t> rgba; };
    std::vector<Level> levels;
    const std::vector<uint8_t>* above = &page.rgba;
    for (int size = page.size; size > 1; size = (size + 1) / 2) {
        Level level{(size + 1) / 2, {}};
        level.rgba.assign((size_t)level.size * level.size * 4, 0);
        for (int y = 0; y < level.size; ++y) for (int x = 0; x < level.size; ++x) {
            int sum[3] = {}, count = 0;
            for (int i = 0; i < 4; ++i) {
                const int px = 2 * x + i % 2, py = 2 * y + i / 2;
                if (px >= size || py >= size) continue;
                const uint8_t* p = &(*above)[((size_t)py * size + px) * 4];
                if (!p[3]) continue;
                for (int k = 0; k < 3; ++k) sum[k] += p[k];
                ++count;
            }
            uint8_t* to = &level.rgba[((size_t)y * level.size + x) * 4];
            for (int k = 0; k < 3 && count; ++k) to[k] = (uint8_t)(sum[k] / count);
            to[3] = count ? 255 : 0;
        }
        levels.push_back(std::move(level));
        above = &levels.back().rgba;
    }
    for (int i = (int)levels.size() - 1; i >= 0; --i) {
        std::vector<uint8_t>& to = i ? levels[i - 1].rgba : page.rgba;
        const int size = i ? levels[i - 1].size : page.size;
        for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
            uint8_t* p = &to[((size_t)y * size + x) * 4];
            if (p[3]) continue;
            const uint8_t* q = &levels[i].rgba[((size_t)(y / 2) * levels[i].size + x / 2) * 4];
            for (int k = 0; k < 3; ++k) p[k] = q[k];
            if (i) p[3] = 255;
        }
    }
    for (size_t i = 3; i < page.rgba.size(); i += 4) page.rgba[i] = 255;
}

void Texturer::Output() {
    if (settings_.hide_unseen)
        for (const Flat& flat : flats_)
            for (int y = 0; flat.hidden && y < kCell; ++y) for (int x = 0; x < kCell; ++x)
                out_.pages[flat.place.page].rgba[((size_t)(flat.place.y * kCell + y) * settings_.page_size + flat.place.x * kCell + x) * 4 + 3] = 0;
    out_.vertices = mesh_.vertices;
    out_.normals = mesh_.normals;
    if (out_.normals.size() != out_.vertices.size()) {
        Mesh copy = mesh_;
        MakeNormals(copy);
        out_.normals = std::move(copy.normals);
    }
    for (uint32_t i = 0; i < nodes_.size(); ++i) {
        const glm::vec2 p = OnPage(i) / (float)settings_.page_size;
        out_.uvs.emplace_back(p.x, 1 - p.y);
    }
    for (int page = 0; page < (int)out_.pages.size(); ++page)
        for (const Chart& chart : charts_)
            for (uint32_t t : chart.triangles) {
                if (PageOf(chart) != page) break;
                out_.triangles.push_back(mesh_.triangles[t]);
                out_.uv_triangles.emplace_back(node_[t * 3], node_[t * 3 + 1], node_[t * 3 + 2]);
                out_.page.push_back(page);
                out_.view.push_back(chart.view);
            }
    out_.charts = (int)charts_.size();
    out_.texel = texel_;
}

}  // namespace

bool MakeTextures(const Mesh& mesh, const std::vector<View>& views, const TextureSettings& settings, const LoadPhoto& load,
                  const TextureProgress& progress, TexturedMesh& out) {
    out = TexturedMesh();
    if (mesh.triangles.empty()) return false;
    std::vector<PhotoPlace> places;
    if (settings.align) {
        AlignPhotos(mesh, views, load, [&](int done) { progress(TextureStep::kAlign, done, (int)views.size()); }, places);
    } else {
        for (const View& view : views) places.emplace_back(view);
    }
    float factor = 1;
    for (int time = 0; ; ++time, factor *= kSimpler) {
        const Mesh simpler = time ? Simplify(mesh, factor) : Mesh();
        Texturer texturer(time ? simpler : mesh, views, places, settings, load, progress, out);
        const bool fits = texturer.Plan(), last = !settings.simplify || time == kSimplerTimes;
        if (!last && (!fits || texturer.Wasteful())) continue;
        if (!fits) return false;
        out.simplified = factor;
        texturer.Finish();
        return true;
    }
}

}  // namespace parallax
