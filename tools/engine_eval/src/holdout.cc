// Is the detail in a mesh real? Compares meshes with depth frames that were left out of the fusion
// (eval_parallax --hold-out K [--hold-gap G]). Detail that is noise cannot predict a frame it never saw.
//
// holdout --dataset DIR --hold-out K a.obj b.obj ...      (meshes in the app's OBJ export frame)
//
// For every left-out frame, each mesh is drawn as a depth image from that frame's pose and compared
// with ARCore's confident depth (>= 0.5) at the same pixels:
//   near1/2/5   share of all those pixels where the mesh is within 1 / 2 / 5 cm
//   median      median error, over pixels where every mesh is within 10 cm
//   relief      small shapes only: depth minus its local mean (9 x 9 pixels), mesh against ARCore,
//               over windows that every mesh fills and that have no depth jump (> 15 cm):
//               corr = correlation; gain = how much of the measured relief the mesh has (1 = all);
//               left = rms relief not explained, against the rms relief measured (mm)
#include <cmath>
#include <cstdio>

#include "common.h"
#include "engine.h"

using namespace eval;

struct Tri { std::vector<glm::vec3> v; std::vector<glm::uvec3> f; };

static Tri load(const std::string& path, float yaw) {
    Tri t;
    FILE* in = fopen(path.c_str(), "r");
    if (!in) { fprintf(stderr, "cannot read %s\n", path.c_str()); exit(1); }
    const ExportFrame e(yaw);
    char line[512];
    while (fgets(line, sizeof line, in)) {
        if (line[0] == 'v' && line[1] == ' ') {
            float x, y, z;
            if (sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3)
                t.v.emplace_back((float)(x * e.s + z * e.c), y, (float)(-x * e.c + z * e.s));  // back to the world
        } else if (line[0] == 'f') {
            unsigned id[4]; int n = 0; char* p = line + 1;
            while (n < 4) { char* q; const long k = strtol(p, &q, 10); if (q == p) break; id[n++] = (unsigned)k - 1; p = q; while (*p && *p != ' ') p++; }
            for (int k = 1; k + 1 < n; ++k) t.f.emplace_back(id[0], id[k], id[k + 1]);
        }
    }
    fclose(in);
    return t;
}

// Depth image of the mesh, sampled at pixel centres; 0 = nothing there.
static std::vector<float> draw(const Tri& t, const glm::mat4& toCamera, const parallax::Camera& c, int w, int h) {
    std::vector<glm::vec3> p(t.v.size());  // u, v, 1/z
    for (size_t i = 0; i < p.size(); ++i) {
        const glm::vec3 q(toCamera * glm::vec4(t.v[i], 1.0f));
        p[i] = q.z > 0.05f ? glm::vec3(c.fx * q.x / q.z + c.cx, c.fy * q.y / q.z + c.cy, 1 / q.z) : glm::vec3(0, 0, -1);
    }
    std::vector<float> inv((size_t)w * h, 0.f);
    for (const glm::uvec3& f : t.f) {
        const glm::vec3 a = p[f.x], b = p[f.y], d = p[f.z];
        if (a.z <= 0 || b.z <= 0 || d.z <= 0) continue;
        const float area = (b.x - a.x) * (d.y - a.y) - (b.y - a.y) * (d.x - a.x);
        if (area == 0) continue;
        const int u0 = std::max(0, (int)std::ceil(std::min({a.x, b.x, d.x}))), u1 = std::min(w - 1, (int)std::floor(std::max({a.x, b.x, d.x})));
        const int v0 = std::max(0, (int)std::ceil(std::min({a.y, b.y, d.y}))), v1 = std::min(h - 1, (int)std::floor(std::max({a.y, b.y, d.y})));
        for (int v = v0; v <= v1; ++v) for (int u = u0; u <= u1; ++u) {
            const float wb = ((u - a.x) * (d.y - a.y) - (v - a.y) * (d.x - a.x)) / area;
            const float wd = ((b.x - a.x) * (v - a.y) - (b.y - a.y) * (u - a.x)) / area;
            if (wb < 0 || wd < 0 || wb + wd > 1) continue;
            float& z = inv[(size_t)v * w + u];
            z = std::max(z, a.z + wb * (b.z - a.z) + wd * (d.z - a.z));  // 1/z is linear on the screen
        }
    }
    for (float& z : inv) z = z > 0 ? 1 / z : 0;
    return inv;
}

int main(int argc, char** argv) {
    std::string dataset; int K = 8; std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        if (s == "--dataset") dataset = argv[++i];
        else if (s == "--hold-out") K = atoi(argv[++i]);
        else paths.push_back(s);
    }
    Dataset ds(dataset);
    int count, width, height; double cx, cy, fx, fy;
    if (!ds.ReadState(count, width, height, cx, cy, fx, fy)) return 1;
    std::vector<Tri> meshes;
    for (auto& p : paths) meshes.push_back(load(p, ds.ReadYaw()));
    const size_t M = meshes.size();
    struct Sums { double near1 = 0, near2 = 0, near5 = 0, mm = 0, cc = 0, mc = 0, rr = 0; std::vector<float> error; };
    std::vector<Sums> sums(M);
    double pixels = 0, relief = 0; int frames = 0;
    for (int i = 0; i < count; i += K) {
        Mat4 pose;
        if (!ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) continue;
        const FrameInfo info = ds.ReadFrameInfo(i);
        parallax::Camera camera{(float)fx, (float)fy, (float)cx, (float)cy};
        if (info.count == 6) camera = {(float)info.v[4], (float)info.v[5], (float)info.v[2], (float)info.v[3]};
        const std::vector<Point> pts = ds.ReadPointCloud(i);
        const parallax::DepthMap depth = parallax::DepthFromPoints((const glm::vec4*)pts.data(), pts.size(), camera);
        if (depth.depth.empty()) continue;
        glm::mat4 toWorld;
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) toWorld[c][r] = pose.m[c][r];
        const int w = depth.width, h = depth.height;
        std::vector<std::vector<float>> z;
        for (auto& m : meshes) z.push_back(draw(m, glm::inverse(toWorld), depth.camera, w, h));
        frames++;
        auto measured = [&](int k) { return depth.weight[k] >= 0.498f && depth.depth[k] > 0.05f ? depth.depth[k] : 0.f; };
        for (int k = 0; k < w * h; ++k) {
            const float d = measured(k);
            if (d <= 0) continue;
            pixels++;
            bool all = true;
            for (size_t m = 0; m < M; ++m) {
                const float e = z[m][k] > 0 ? std::fabs(z[m][k] - d) : 1e9f;
                sums[m].near1 += e < 0.01f; sums[m].near2 += e < 0.02f; sums[m].near5 += e < 0.05f;
                all = all && e < 0.10f;
            }
            if (all) for (size_t m = 0; m < M; ++m) sums[m].error.push_back(std::fabs(z[m][k] - d));
        }
        const int R = 4;
        std::vector<double> bump(M);
        for (int v = R; v < h - R; v += 2) for (int u = R; u < w - R; u += 2) {
            // relief in inverse depth (a flat wall is linear there), scaled to metres
            auto high = [&](const std::vector<float>* image, double& out) {
                double sum = 0, lo = 1e9, hi = 0;
                for (int dv = -R; dv <= R; ++dv) for (int du = -R; du <= R; ++du) {
                    const int k = (v + dv) * w + u + du;
                    const float d = image ? (*image)[k] : measured(k);
                    if (d <= 0) return false;
                    sum += 1 / d; lo = std::min(lo, (double)d); hi = std::max(hi, (double)d);
                }
                if (hi - lo > 0.15) return false;
                const int k = v * w + u;
                const double d = image ? (*image)[k] : measured(k);
                out = (sum / ((2 * R + 1) * (2 * R + 1)) - 1 / d) * d * d;
                return true;
            };
            double c;
            if (!high(nullptr, c)) continue;
            bool all = true;
            for (size_t m = 0; m < M && all; ++m) all = high(&z[m], bump[m]);
            if (!all) continue;
            relief++;
            for (size_t m = 0; m < M; ++m) {
                sums[m].mm += bump[m] * bump[m]; sums[m].cc += c * c; sums[m].mc += bump[m] * c;
                sums[m].rr += (bump[m] - c) * (bump[m] - c);
            }
        }
    }
    printf("%s: %d left-out frames, %.0f depth pixels, %.0f relief windows\n", dataset.c_str(), frames, pixels, relief);
    for (size_t m = 0; m < M; ++m) {
        Sums& s = sums[m];
        std::nth_element(s.error.begin(), s.error.begin() + s.error.size() / 2, s.error.end());
        printf("  %-34s near1 %.3f near2 %.3f near5 %.3f median %.1f mm | relief corr %.3f gain %.2f left %.2f of %.2f mm\n",
               paths[m].substr(paths[m].find_last_of("/\\") + 1).c_str(), s.near1 / pixels, s.near2 / pixels, s.near5 / pixels,
               1000 * s.error[s.error.size() / 2], s.mc / std::sqrt(s.mm * s.cc), s.mc / s.cc, 1000 * std::sqrt(s.rr / relief), 1000 * std::sqrt(s.cc / relief));
    }
    return 0;
}
