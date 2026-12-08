// Shared harness helpers: welded coloured mesh, PLY + OBJ writers, process memory, timing, JSON.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif
#include "dataset.h"

namespace eval {

struct MeshOut {
    std::vector<float> v;        // xyz, export frame
    std::vector<uint8_t> c;      // rgb
    std::vector<uint32_t> f;     // triangles
    std::unordered_map<uint64_t, std::vector<uint32_t>> lookup;  // bucket -> vertex ids

    // Vertices at exactly the same float position (block/segment seams, triangle soups) become
    // one vertex: the engines emit seam vertices with identical coordinates.
    uint32_t vertex(float x, float y, float z, const uint8_t* rgb) {
        uint32_t bx, by, bz;
        memcpy(&bx, &x, 4); memcpy(&by, &y, 4); memcpy(&bz, &z, 4);
        uint64_t key = (uint64_t)bx * 73856093ull ^ (uint64_t)by * 19349663ull ^ (uint64_t)bz * 83492791ull;
        auto& bucket = lookup[key];
        for (uint32_t id : bucket)
            if (v[3 * id] == x && v[3 * id + 1] == y && v[3 * id + 2] == z) return id;
        uint32_t id = (uint32_t)(v.size() / 3);
        v.push_back(x); v.push_back(y); v.push_back(z);
        c.push_back(rgb[0]); c.push_back(rgb[1]); c.push_back(rgb[2]);
        bucket.push_back(id);
        return id;
    }
    void triangle(uint32_t a, uint32_t b, uint32_t cc) {
        if (a == b || b == cc || a == cc) return;
        f.push_back(a); f.push_back(b); f.push_back(cc);
    }
    size_t vertices() const { return v.size() / 3; }
    size_t faces() const { return f.size() / 3; }

    bool writePly(const std::string& path) const {
        FILE* out = fopen(path.c_str(), "wb");
        if (!out) return false;
        fprintf(out, "ply\nformat binary_little_endian 1.0\nelement vertex %zu\n"
                     "property float x\nproperty float y\nproperty float z\n"
                     "property uchar red\nproperty uchar green\nproperty uchar blue\n"
                     "element face %zu\nproperty list uchar int vertex_indices\nend_header\n",
                vertices(), faces());
        for (size_t i = 0; i < vertices(); ++i) {
            fwrite(&v[3 * i], 4, 3, out);
            fwrite(&c[3 * i], 1, 3, out);
        }
        for (size_t i = 0; i < faces(); ++i) {
            uint8_t three = 3;
            fwrite(&three, 1, 1, out);
            fwrite(&f[3 * i], 4, 3, out);
        }
        return fclose(out) == 0;
    }
    // OBJ with vertex colours ("v x y z r g b", 0..1): tools/mesh_stats.py and
    // tools/ml/compare_meshes.py read OBJ.
    bool writeObj(const std::string& path) const {
        FILE* out = fopen(path.c_str(), "w");
        if (!out) return false;
        for (size_t i = 0; i < vertices(); ++i)
            fprintf(out, "v %.6f %.6f %.6f %.4f %.4f %.4f\n", v[3 * i], v[3 * i + 1], v[3 * i + 2],
                    c[3 * i] / 255.0, c[3 * i + 1] / 255.0, c[3 * i + 2] / 255.0);
        for (size_t i = 0; i < faces(); ++i)
            fprintf(out, "f %u %u %u\n", f[3 * i] + 1, f[3 * i + 1] + 1, f[3 * i + 2] + 1);
        return fclose(out) == 0;
    }
};

struct Memory {
    double peak_working_set_mb = 0, peak_private_mb = 0, working_set_mb = 0;
};

inline Memory processMemory() {
    Memory m;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc))) {
        m.peak_working_set_mb = pmc.PeakWorkingSetSize / 1048576.0;
        m.peak_private_mb = pmc.PeakPagefileUsage / 1048576.0;
        m.working_set_mb = pmc.WorkingSetSize / 1048576.0;
    }
#endif
    return m;
}

struct Clock {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    double ms() const {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
};

// Tiny flat JSON object writer for the run summary.
struct Json {
    std::vector<std::pair<std::string, std::string>> items;
    void num(const std::string& k, double x) { char b[64]; snprintf(b, sizeof(b), "%.10g", x); items.emplace_back(k, b); }
    void str(const std::string& k, const std::string& s) {
        std::string e = "\"";
        for (char ch : s) { if (ch == '\\' || ch == '"') e += '\\'; e += ch; }
        items.emplace_back(k, e + "\"");
    }
    // p50 / p90 / max of per-frame values, as <key>_p50 etc.
    void stats(const std::string& k, std::vector<double> v) {
        if (v.empty()) return;
        std::sort(v.begin(), v.end());
        num(k + "_p50", v[v.size() / 2]);
        num(k + "_p90", v[std::min(v.size() - 1, (size_t)(0.9 * v.size()))]);
        num(k + "_max", v.back());
    }
    bool write(const std::string& path) const {
        FILE* out = fopen(path.c_str(), "w");
        if (!out) return false;
        fprintf(out, "{\n");
        for (size_t i = 0; i < items.size(); ++i)
            fprintf(out, "  \"%s\": %s%s\n", items[i].first.c_str(), items[i].second.c_str(), i + 1 < items.size() ? "," : "");
        fprintf(out, "}\n");
        return fclose(out) == 0;
    }
};

// argv helper: --key value
inline std::map<std::string, std::string> parseArgs(int argc, char** argv) {
    std::map<std::string, std::string> a;
    for (int i = 1; i < argc; ++i) {
        std::string k = argv[i];
        if (k.rfind("--", 0) == 0) {
            std::string val = (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) ? argv[++i] : "1";
            a[k.substr(2)] = val;
        }
    }
    return a;
}

}  // namespace eval
