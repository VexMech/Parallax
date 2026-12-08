// Read-only reader for the app's scan datasets (<n>.jpg/.mat/.pcl/.tms + state.txt + rotation.txt).
//
// Mirrors common/data/dataset.cc exactly (same fscanf formats, same defaults) without its Android,
// GL and Tango3DR dependencies, so poses and intrinsics are interpreted as the app does:
//   ReadState      -> state.txt  "count width height cx cy fx fy"
//   ReadFrameInfo  -> <n>.tms    "timestamp sharpness cx cy fx fy" (full-size pixels, step 2+)
//   ReadPose       -> <n>.mat    MAX_CAMERA (3) glm::mat4, each "%f %f %f %f" line is one COLUMN
//                                (glm mat[j][0..3]); [0] = COLOR_CAMERA, camera-to-world, OpenCV
//                                axes (x right, y down, z forward: see ARCoreService::GetPose)
//   ReadPointCloud -> <n>.pcl    uint32 count + count * float[4] (x, y, z in the COLOR_CAMERA frame,
//                                4th value = ARCore confidence 0..1)
//   ReadYaw        -> rotation.txt, default -90; the OBJ export rotates the world by -yaw about y
//                                (exporter.cc: x' = x*s - z*c, z' = x*c + z*s, s = sin(-yaw), c = cos(-yaw))
// Undo (common/thread/reconstr.cc) skips frames without .mat or .pcl and uses the per-frame
// intrinsics from .tms when all 6 values are present, the state calibration otherwise.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace eval {

struct Mat4 {
    float m[4][4];  // m[column][row], as glm::mat4
    // camera point -> world
    void apply(const float* p, double* out) const {
        for (int r = 0; r < 3; ++r)
            out[r] = (double)m[0][r] * p[0] + (double)m[1][r] * p[1] + (double)m[2][r] * p[2] + m[3][r];
    }
};

struct Point { float x, y, z, conf; };

struct FrameInfo { int count = 0; double v[6] = {0, 0, 0, 0, 0, 0}; };

class Dataset {
public:
    explicit Dataset(const std::string& path) : dir(path) {}

    std::string FileName(int index, const char* ext) const {
        char number[16];
        snprintf(number, sizeof(number), "%08d", index);
        return dir + "/" + number + ext;
    }

    bool ReadState(int& count, int& width, int& height, double& cx, double& cy, double& fx, double& fy) const {
        FILE* f = fopen((dir + "/state.txt").c_str(), "r");
        if (!f) return false;
        int n = fscanf(f, "%d %d %d %lf %lf %lf %lf\n", &count, &width, &height, &cx, &cy, &fx, &fy);
        fclose(f);
        return n == 7;
    }

    float ReadYaw() const {
        float yaw = -90;
        FILE* f = fopen((dir + "/rotation.txt").c_str(), "r");
        if (f) { if (fscanf(f, "%f\n", &yaw) != 1) yaw = -90; fclose(f); }
        return yaw;
    }

    FrameInfo ReadFrameInfo(int index) const {
        FrameInfo info;
        FILE* f = fopen(FileName(index, ".tms").c_str(), "r");
        if (f) {
            while (info.count < 6 && fscanf(f, "%lf", &info.v[info.count]) == 1) info.count++;
            fclose(f);
        }
        return info;
    }

    bool HasPose(int index) const {
        FILE* f = fopen(FileName(index, ".mat").c_str(), "r");
        if (!f) return false;
        fclose(f);
        return true;
    }

    // COLOR_CAMERA pose (the first of the three matrices), as Dataset::ReadPose(i)[COLOR_CAMERA]
    bool ReadColorPose(int index, Mat4& out) const {
        FILE* f = fopen(FileName(index, ".mat").c_str(), "r");
        if (!f) return false;
        for (int j = 0; j < 4; j++) {
            if (feof(f)) { fclose(f); return false; }
            if (fscanf(f, "%f %f %f %f\n", &out.m[j][0], &out.m[j][1], &out.m[j][2], &out.m[j][3]) != 4) {
                fclose(f);
                return false;
            }
        }
        fclose(f);
        return true;
    }

    bool HasPointCloud(int index) const {
        FILE* f = fopen(FileName(index, ".pcl").c_str(), "rb");
        if (!f) return false;
        uint32_t n = 0;
        bool ok = fread(&n, sizeof(n), 1, f) == 1;
        fclose(f);
        return ok;
    }

    std::vector<Point> ReadPointCloud(int index) const {
        std::vector<Point> pts;
        FILE* f = fopen(FileName(index, ".pcl").c_str(), "rb");
        if (!f) return pts;
        uint32_t n = 0;
        if (fread(&n, sizeof(n), 1, f) == 1) {
            pts.resize(n);
            size_t got = n ? fread(pts.data(), sizeof(Point), n, f) : 0;
            pts.resize(got);  // keep only the points read (truncated file), as the app does
        }
        fclose(f);
        return pts;
    }

    std::string dir;
};

// World (dataset) frame -> the frame of the app's OBJ export (rotation by -yaw about y).
struct ExportFrame {
    double s = 0, c = 1;
    explicit ExportFrame(float yaw_deg = 0) {
        double yaw = yaw_deg * 3.14159265358979323846 / 180.0;
        s = std::sin(-yaw);
        c = std::cos(-yaw);
    }
    void apply(const double* v, double* out) const {
        double x = v[0], y = v[1], z = v[2];
        out[0] = x * s - z * c;
        out[1] = y;
        out[2] = x * c + z * s;
    }
};

}  // namespace eval
