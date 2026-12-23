#include <ml/ai_points.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <android/log.h>

#include <data/image.h>
#include <ml/depth_align.h>

// adb logcat -s 3DScanAI
#define AI_LOG(...) __android_log_print(ANDROID_LOG_INFO, "3DScanAI", __VA_ARGS__)

namespace oc {
    namespace ml {

        namespace {

            const float kNeighbourWeight = 0.5f;   // fit weight of a neighbouring frame's point
            const float kEdgeJump = 0.08f;         // relative depth step to a grid neighbour = edge
            const int kMaxGapCells = 20;           // AI only within this many cells of ARCore depth
            const float kRangeMargin = 1.3f;       // AI depth within the fit samples' range x/÷ this
            const float kLocalCell = 135.0f;       // local correction cell (px of the 1080 x 1920 frame)
            const size_t kLocalMinSamples = 5;     // ARCore points needed in a cell

            float Bilinear(const std::vector<float>& img, int w, int h, float x, float y) {
                x = std::min(std::max(x, 0.0f), w - 1.001f);
                y = std::min(std::max(y, 0.0f), h - 1.001f);
                int x0 = (int)x, y0 = (int)y;
                float fx = x - x0, fy = y - y0;
                const float* p = &img[(size_t)y0 * w + x0];
                return p[0] * (1 - fx) * (1 - fy) + p[1] * fx * (1 - fy) + p[w] * (1 - fx) * fy + p[w + 1] * fx * fy;
            }

            // Dense prompt (Prompt Depth Anything) from points: cell mean, then nearest fill.
            bool MakePrompt(const std::vector<glm::vec3>& uvz, int img_w, int img_h, int pw, int ph,
                            std::vector<float>& prompt, float& lo, float& hi) {
                std::vector<double> sum((size_t)pw * ph, 0);
                std::vector<int> cnt((size_t)pw * ph, 0);
                for (const glm::vec3& p : uvz) {
                    int gx = std::min(pw - 1, std::max(0, (int)(p.x / img_w * pw)));
                    int gy = std::min(ph - 1, std::max(0, (int)(p.y / img_h * ph)));
                    sum[(size_t)gy * pw + gx] += p.z;
                    cnt[(size_t)gy * pw + gx]++;
                }
                prompt.assign((size_t)pw * ph, 0.0f);
                std::deque<int> queue;
                std::vector<char> have((size_t)pw * ph, 0);
                for (size_t i = 0; i < cnt.size(); i++) {
                    if (cnt[i] > 0) {
                        prompt[i] = (float)(sum[i] / cnt[i]);
                        have[i] = 1;
                        queue.push_back((int)i);
                    }
                }
                if (queue.empty())
                    return false;
                while (!queue.empty()) {   // nearest fill (breadth first, 4-neighbours)
                    int i = queue.front();
                    queue.pop_front();
                    int x = i % pw, y = i / pw;
                    const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (auto& d : nb) {
                        int nx = x + d[0], ny = y + d[1];
                        if (nx < 0 || ny < 0 || nx >= pw || ny >= ph) continue;
                        int j = ny * pw + nx;
                        if (have[j]) continue;
                        have[j] = 1;
                        prompt[j] = prompt[i];
                        queue.push_back(j);
                    }
                }
                lo = *std::min_element(prompt.begin(), prompt.end());
                hi = *std::max_element(prompt.begin(), prompt.end());
                if (hi - lo < 1e-3f) hi = lo + 1e-3f;
                for (float& v : prompt) v = (v - lo) / (hi - lo);
                return true;
            }

            // Local correction of the globally fitted AI depth (tools/ml/eval.py --local): the median
            // log(ARCore / AI) depth ratio per cell of a coarse grid, empty cells from the nearest
            // filled cell, bilinear between cell centres. On the desk dataset it cut the hold-out
            // error in 540 x 640 px gaps from 3.3 % to 2.3 % (median; docs/TESTING.md).
            class LocalCorrection {
            public:
                LocalCorrection(int img_w, int img_h, float cell) : cell_(cell) {
                    gw_ = std::max(1, (int)std::ceil(img_w / cell));
                    gh_ = std::max(1, (int)std::ceil(img_h / cell));
                    values_.resize((size_t)gw_ * gh_);
                }

                void Add(float u, float v, float log_ratio) {
                    int x = std::min(gw_ - 1, std::max(0, (int)(u / cell_)));
                    int y = std::min(gh_ - 1, std::max(0, (int)(v / cell_)));
                    values_[(size_t)y * gw_ + x].push_back(log_ratio);
                }

                // medians and nearest fill; false if no cell has enough samples
                bool Build(size_t min_samples) {
                    grid_.assign(values_.size(), 0.0f);
                    std::vector<char> have(values_.size(), 0);
                    std::deque<int> queue;
                    for (size_t i = 0; i < values_.size(); i++) {
                        std::vector<float>& v = values_[i];
                        if (v.size() < min_samples) continue;
                        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
                        grid_[i] = v[v.size() / 2];
                        have[i] = 1;
                        queue.push_back((int)i);
                    }
                    if (queue.empty()) return false;
                    while (!queue.empty()) {
                        int i = queue.front();
                        queue.pop_front();
                        int x = i % gw_, y = i / gw_;
                        const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                        for (auto& d : nb) {
                            int nx = x + d[0], ny = y + d[1];
                            if (nx < 0 || ny < 0 || nx >= gw_ || ny >= gh_) continue;
                            int j = ny * gw_ + nx;
                            if (have[j]) continue;
                            have[j] = 1;
                            grid_[j] = grid_[i];
                            queue.push_back(j);
                        }
                    }
                    return true;
                }

                float Factor(float u, float v) const {
                    float fx = std::min(std::max(u / cell_ - 0.5f, 0.0f), gw_ - 1.001f);
                    float fy = std::min(std::max(v / cell_ - 0.5f, 0.0f), gh_ - 1.001f);
                    int x0 = std::min((int)fx, std::max(0, gw_ - 2)), y0 = std::min((int)fy, std::max(0, gh_ - 2));
                    int x1 = std::min(x0 + 1, gw_ - 1), y1 = std::min(y0 + 1, gh_ - 1);
                    float tx = fx - x0, ty = fy - y0;
                    float c = grid_[(size_t)y0 * gw_ + x0] * (1 - tx) * (1 - ty) + grid_[(size_t)y0 * gw_ + x1] * tx * (1 - ty) +
                              grid_[(size_t)y1 * gw_ + x0] * (1 - tx) * ty + grid_[(size_t)y1 * gw_ + x1] * tx * ty;
                    return std::exp(c);
                }

            private:
                float cell_;
                int gw_ = 1, gh_ = 1;
                std::vector<std::vector<float> > values_;
                std::vector<float> grid_;
            };

            // Breadth-first distance (in cells) to the nearest marked cell.
            std::vector<int> CellDistance(const std::vector<char>& marked, int gw, int gh) {
                std::vector<int> dist(marked.size(), INT32_MAX);
                std::deque<int> queue;
                for (size_t i = 0; i < marked.size(); i++)
                    if (marked[i]) { dist[i] = 0; queue.push_back((int)i); }
                while (!queue.empty()) {
                    int i = queue.front();
                    queue.pop_front();
                    int x = i % gw, y = i / gw;
                    const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (auto& d : nb) {
                        int nx = x + d[0], ny = y + d[1];
                        if (nx < 0 || ny < 0 || nx >= gw || ny >= gh) continue;
                        int j = ny * gw + nx;
                        if (dist[j] != INT32_MAX) continue;
                        dist[j] = dist[i] + 1;
                        queue.push_back(j);
                    }
                }
                return dist;
            }
        }

        std::unique_ptr<AiPoints> AiPoints::Load(const AiOptions& options, std::string* error) {
            std::unique_ptr<AiPoints> ai(new AiPoints());
            ai->options_ = options;
            ai->estimator_ = DepthEstimator::Load(options.model, error);
            if (!ai->estimator_) return nullptr;
            AI_LOG("model loaded: %s %s", options.model.name.c_str(), options.model.version.c_str());
            return ai;
        }

        std::vector<glm::vec4> AiPoints::Get(int index, const std::string& jpeg, int width, int height, const AiFrame& frame,
                                             const std::vector<const AiFrame*>& neighbours) {
            const DepthModelSpec& spec = estimator_->Spec();
            const int gw = options_.grid_w, gh = options_.grid_h;
            std::vector<glm::vec4> points;
            Image image(jpeg);
            if (!(frame.fx > 0 && frame.fy > 0) || image.GetWidth() != width || image.GetHeight() != height) {
                stats_.failed++;
                AI_LOG("frame %d: no AI depth (no intrinsics or unreadable image)", index);
                return points;
            }

            // own confident points (u, v, z) and the grid cells they cover
            std::vector<glm::vec3> own;
            std::vector<char> covered((size_t)gw * gh, 0);
            for (const glm::vec3& p : frame.confident) {
                float u = frame.fx * p.x / p.z + frame.cx, v = frame.fy * p.y / p.z + frame.cy;
                if (u < 0 || v < 0 || u >= width || v >= height) continue;
                own.emplace_back(u, v, p.z);
                int gx = (int)(u / width * gw), gy = (int)(v / height * gh);
                for (int dy = -1; dy <= 1; dy++)          // dilated by one cell
                    for (int dx = -1; dx <= 1; dx++) {
                        int x = gx + dx, y = gy + dy;
                        if (x >= 0 && y >= 0 && x < gw && y < gh) covered[(size_t)y * gw + x] = 1;
                    }
            }
            float plo = 0, phi = 1;
            std::vector<float> out, prompt;
            std::string error;
            double infer_ms = 0;
            const bool prompted = spec.kind == DepthKind::METRIC_PROMPT;
            // Image loads JPEGs bottom row first
            if ((prompted && !MakePrompt(own, width, height, spec.prompt_width, spec.prompt_height, prompt, plo, phi)) ||
                !estimator_->Run(image.GetData(), width, height, true, prompted ? prompt.data() : nullptr, out, &error, &infer_ms)) {
                stats_.failed++;
                AI_LOG("frame %d: no AI depth (%s)", index, error.c_str());
                return points;
            }
            stats_.inference_ms += infer_ms;
            const float sx = spec.width / (float)width, sy = spec.height / (float)height;
            auto sample = [&](float u, float v) {
                return Bilinear(out, spec.width, spec.height, (u + 0.5f) * sx - 0.5f, (v + 0.5f) * sy - 0.5f);
            };
            std::vector<AlignSample> samples;
            samples.reserve(own.size() * 2);
            float zmin = 1e9f, zmax = 0;
            for (const glm::vec3& p : own) {
                samples.push_back({sample(p.x, p.y), p.z, 1.0f});
                zmin = std::min(zmin, p.z);
                zmax = std::max(zmax, p.z);
            }
            // neighbouring frames' confident points seen from this frame: more inliers
            // and a fit that agrees with the frames around it (temporal smoothing)
            for (const AiFrame* other : neighbours) {
                const glm::mat4 to_camera = glm::inverse(frame.pose) * other->pose;
                for (size_t n = 0; n < other->confident.size(); n += 2) {
                    glm::vec4 c = to_camera * glm::vec4(other->confident[n], 1.0f);
                    if (c.z <= 0.05f) continue;
                    float u = frame.fx * c.x / c.z + frame.cx, v = frame.fy * c.y / c.z + frame.cy;
                    if (u < 0 || v < 0 || u >= width || v >= height) continue;
                    samples.push_back({sample(u, v), c.z, kNeighbourWeight});
                }
            }
            DepthFit fit = FitDepth(spec.kind, samples, plo, phi, false);
            const bool accepted = FitAcceptable(fit);
            int masked = 0, edges = 0, range = 0, far = 0;
            if (accepted) {
                stats_.fitted++;
                // local correction from the frame's own confident points
                LocalCorrection local(width, height, kLocalCell);
                for (size_t n = 0; n < own.size(); n++) {
                    float zf = fit.Metric(spec.kind, samples[n].r, plo, phi);
                    if (zf > 0) local.Add(own[n].x, own[n].y, std::log(own[n].z / zf));
                }
                const bool corrected = !prompted && local.Build(kLocalMinSamples);
                auto u_of = [&](int x) { return (x + 0.5f) * width / gw - 0.5f; };
                auto v_of = [&](int y) { return (y + 0.5f) * height / gh - 0.5f; };
                std::vector<float> z((size_t)gw * gh);
                for (int y = 0; y < gh; y++)
                    for (int x = 0; x < gw; x++) {
                        float d = fit.Metric(spec.kind, sample(u_of(x), v_of(y)), plo, phi);
                        z[(size_t)y * gw + x] = (corrected && d > 0) ? d * local.Factor(u_of(x), v_of(y)) : d;
                    }
                std::vector<int> dist = CellDistance(covered, gw, gh);
                const float lo = std::max(options_.min_depth, zmin / kRangeMargin);
                const float hi = std::min(options_.max_depth, zmax * kRangeMargin);
                for (int y = 0; y < gh; y++) {
                    for (int x = 0; x < gw; x++) {
                        size_t c = (size_t)y * gw + x;
                        if (covered[c]) { masked++; continue; }        // ARCore has depth here
                        if (dist[c] > kMaxGapCells) { far++; continue; }
                        float d = z[c];
                        if (!(d >= lo && d <= hi)) { range++; continue; }
                        bool edge = false;
                        const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                        for (auto& o : nb) {
                            int nx = x + o[0], ny = y + o[1];
                            if (nx < 0 || ny < 0 || nx >= gw || ny >= gh) { edge = true; break; }
                            float dn = z[(size_t)ny * gw + nx];
                            if (!(dn > 0) || std::fabs(dn - d) > kEdgeJump * d) { edge = true; break; }
                        }
                        if (edge) { edges++; continue; }
                        points.emplace_back((u_of(x) - frame.cx) * d / frame.fx, (v_of(y) - frame.cy) * d / frame.fy, d, options_.weight);
                    }
                }
            } else {
                stats_.rejected_fit++;
            }
            stats_.points += (long long)points.size();
            AI_LOG("frame %d: infer %.0f ms, fit %s scale %.4f shift %.4f samples %d inliers %d (%.0f%%) "
                   "median err %.3f, AI points %d (masked %d, edge %d, range %d, far %d)",
                   index, infer_ms, accepted ? "ok" : "REJECTED", fit.scale, fit.shift, fit.samples,
                   fit.inliers, fit.samples ? 100.0 * fit.inliers / fit.samples : 0.0, fit.median_error,
                   (int)points.size(), masked, edges, range, far);
            return points;
        }
    }
}
