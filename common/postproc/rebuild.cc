#include <postproc/rebuild.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <sstream>
#include <time.h>

#include <engine.h>
#include <thread/errors.h>
#include <thread/reconstr.h>

namespace oc {

    namespace {
        const int kNeighbours = 2;             // frames before and after that stabilise the AI depth of a frame
        const float kMinPieceArea = 0.02f;     // smaller loose pieces are left out (m2)

        enum AiState { AI_IDLE, AI_RUNNING, AI_SKIPPED };
        std::atomic<int> ai_state(AI_IDLE);

        struct Frame {
            bool ok = false;
            parallax::DepthMap depth;
            ml::AiFrame ai;   // intrinsics and pose; its points only for AI depth
        };

        // Leaves out the same frames as Reconstruction::Undo and uses the same intrinsics.
        Frame Load(Dataset* dataset, int index, const ml::AiFrame& state) {
            Frame frame;
            if (!dataset->HasPose(index) || !dataset->HasPointCloud(index)) {
                Errors::Report("rebuild: frame without pose or points", index);
                return frame;
            }
            frame.ok = true;
            frame.ai = state;
            double info[6];
            if (dataset->ReadFrameInfo(index, info) == 6) {
                frame.ai.cx = (float)info[2];
                frame.ai.cy = (float)info[3];
                frame.ai.fx = (float)info[4];
                frame.ai.fy = (float)info[5];
            }
            frame.ai.pose = dataset->ReadPose(index)[COLOR_CAMERA];
            Tango3DR_PointCloud points = dataset->ReadPointCloud(index);
            frame.depth = parallax::DepthFromPoints((const glm::vec4*)points.points, points.num_points,
                                                    {frame.ai.fx, frame.ai.fy, frame.ai.cx, frame.ai.cy});
            Tango3DR_PointCloud_destroy(&points);
            return frame;
        }

        // Second pass: Load, and the depth agrees with the model of all frames.
        Frame LoadAligned(Dataset* dataset, int index, const ml::AiFrame& state, const parallax::Mesh& model) {
            Frame frame = Load(dataset, index, state);
            if (!frame.ok) return frame;
            parallax::AlignToModel(frame.depth, model, frame.ai.pose);
            const parallax::DepthMap& map = frame.depth;
            for (int v = 0; v < map.height; v++)
                for (int u = 0; u < map.width; u++) {
                    const float z = map.depth[(size_t)v * map.width + u];
                    if ((z > 0.05f) && ml::AiFrame::Confident(map.weight[(size_t)v * map.width + u]))
                        frame.ai.confident.emplace_back((u - map.camera.cx) / map.camera.fx * z, (v - map.camera.cy) / map.camera.fy * z, z);
                }
            return frame;
        }

        bool WriteObj(const parallax::Mesh& mesh, const std::string& path) {
            const std::string temp = path + ".tmp";
            FILE* file = fopen(temp.c_str(), "w");
            if (!file) return false;
            bool ok = true;
            for (size_t i = 0; ok && (i < mesh.vertices.size()); i++) {
                const glm::vec3 v = mesh.vertices[i], n = mesh.normals[i];
                ok = fprintf(file, "v %f %f %f\nvn %f %f %f\n", v.x, v.y, v.z, n.x, n.y, n.z) > 0;
            }
            for (size_t i = 0; ok && (i < mesh.triangles.size()); i++) {
                const glm::uvec3 t = mesh.triangles[i] + 1u;
                ok = fprintf(file, "f %u//%u %u//%u %u//%u\n", t.x, t.x, t.y, t.y, t.z, t.z) > 0;
            }
            ok = (fclose(file) == 0) && ok && (rename(temp.c_str(), path.c_str()) == 0);
            if (!ok) remove(temp.c_str());
            return ok;
        }

        // The second pass; false if the user skipped the AI depth meanwhile.
        bool FuseAligned(Reconstruction* r, const parallax::Mesh& model, int count, int width, int height,
                         const ml::AiFrame& state, ml::AiPoints* ai, parallax::Engine& engine) {
            std::map<int, Frame> window;   // the frames around the current one: long scans do not hold them all
            for (int i = 0; i < count; i++) {
                std::ostringstream event;
                if (ai) event << "AIDEPTH " << i + 1 << "/" << count;
                else event << "CONVERT " << count + i + 1 << "/" << 2 * count;
                r->texturize.SetEvent(event.str());
                const int around = ai ? kNeighbours : 0;
                while (!window.empty() && (window.begin()->first < i - around))
                    window.erase(window.begin());
                for (int j = std::max(0, i - around); j <= std::min(count - 1, i + around); j++)
                    if (!window.count(j)) window[j] = LoadAligned(r->dataset, j, state, model);
                const Frame& frame = window[i];
                if (!frame.ok) continue;
                engine.Integrate(frame.depth, parallax::ColourImage(), frame.ai.pose);
                if (!ai) continue;
                std::vector<const ml::AiFrame*> neighbours;
                for (auto& other : window)
                    if ((other.first != i) && other.second.ok) neighbours.push_back(&other.second.ai);
                const std::vector<glm::vec4> points = ai->Get(i, r->dataset->GetFileName(i, ".jpg"), width, height, frame.ai, neighbours);
                if (ai_state == AI_SKIPPED) return false;
                const parallax::Camera colour{frame.ai.fx, frame.ai.fy, frame.ai.cx, frame.ai.cy};
                engine.Integrate(parallax::DepthFromPoints(points.data(), points.size(), colour), parallax::ColourImage(), frame.ai.pose);
            }
            return true;
        }
    }

    bool SkipAi() {
        int running = AI_RUNNING;
        return ai_state.compare_exchange_strong(running, AI_SKIPPED) || (running == AI_SKIPPED);
    }

    bool Rebuild(Reconstruction* r, const RebuildOptions& options, std::string* error) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        r->binder_.Acquire();
        if (options.ai) ai_state = AI_RUNNING;
        struct Release {
            Reconstruction* r;
            ~Release() {
                ai_state = AI_IDLE;
                r->texturize.SetEvent("");
                r->binder_.Release();
            }
        } release{r};
        try {
            Dataset* dataset = r->dataset;
            dataset->Flush();   // the images are read with Image, not through the Dataset
            int count = 0, width = 0, height = 0;
            double cx = 0, cy = 0, fx = 0, fy = 0;
            dataset->ReadState(count, width, height, cx, cy, fx, fy);
            ml::AiFrame state;
            state.cx = (float)cx;
            state.cy = (float)cy;
            state.fx = (float)fx;
            state.fy = (float)fy;

            parallax::Settings settings;
            settings.voxel = options.voxel;
            settings.max_depth = options.max_depth;
            settings.sure_depth = 1;
            parallax::Engine engine(settings);
            for (int i = 0; i < count; i++) {
                std::ostringstream event;
                event << "CONVERT " << i + 1 << "/" << (options.ai ? count : 2 * count);
                r->texturize.SetEvent(event.str());
                const Frame frame = Load(dataset, i, state);
                if (frame.ok) engine.Integrate(frame.depth, parallax::ColourImage(), frame.ai.pose);
            }
            const parallax::Mesh model = engine.FullMesh();
            engine.Clear();

            std::unique_ptr<ml::AiPoints> ai;
            if (options.ai && (ai_state == AI_RUNNING)) {
                std::string problem;
                ai = ml::AiPoints::Load(*options.ai, &problem);
                if (!ai) LOGE("Rebuild: no AI depth: %s", problem.c_str());
            }
            bool with_ai = ai && FuseAligned(r, model, count, width, height, state, ai.get(), engine);
            int running = AI_RUNNING;
            //from here on Back does not skip the AI depth any more; if it just did, it counts
            if (options.ai && !ai_state.compare_exchange_strong(running, AI_IDLE)) with_ai = false;
            ai_state = AI_IDLE;
            r->texturize.SetEvent("");   // no "AI depth" and nothing to skip any more
            if (!with_ai) {
                engine.Clear();
                FuseAligned(r, model, count, width, height, state, nullptr, engine);
            }

            const parallax::Mesh mesh = engine.FullMesh(kMinPieceArea);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            LOGI("Rebuild: %d frames, voxel %.3f, %zu blocks (%.0f MB), %zu triangles, %.1f s", count, options.voxel,
                 engine.BlockCount(), engine.MemoryBytes() / 1048576.0, mesh.triangles.size(),
                 (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9);
            if (ai) {
                const ml::AiStats& s = ai->Stats();
                LOGI("Rebuild: AI depth %s: %d frames fitted, %d fits rejected, %d without AI depth, %lld points, %.0f ms per frame",
                     with_ai ? "used" : "skipped", s.fitted, s.rejected_fit, s.failed, s.points,
                     s.inference_ms / std::max(1, s.fitted + s.rejected_fit));
            }
            if (mesh.triangles.empty()) {
                *error = "no surface";
                return false;
            }
            if (!WriteObj(mesh, options.output)) {
                *error = "cannot write " + options.output;
                return false;
            }
            return true;
        } catch (const std::exception& e) {   // mostly std::bad_alloc
            *error = e.what();
            return false;
        }
    }
}
