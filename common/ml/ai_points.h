#ifndef ML_AI_POINTS_H
#define ML_AI_POINTS_H

#include <memory>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <ml/depth_model.h>

namespace oc {
    namespace ml {

        struct AiOptions {
            DepthModelSpec model;
            float min_depth = 0.3f;     // AI points closer or farther than this are not used (m)
            float max_depth = 4.0f;
            float weight = 0.3f;        // of the AI points; ARCore's are 0.5 (filled) to 1
            int grid_w = 90, grid_h = 160;   // AI samples per frame (the 160 x 90 raw depth grid, portrait)
        };

        // One dataset frame as the AI depth needs it.
        struct AiFrame {
            float cx = 0, cy = 0, fx = 0, fy = 0;   // of the colour image
            glm::mat4 pose;                         // camera to world
            std::vector<glm::vec3> confident;       // ARCore's sure points, in the camera frame
            // Sure: this weight or more, i.e. ARCore raw pixels at confidence >= 128 (arcore.cc: weight =
            // confidence / 255); hole-filled and wall points have 0.5.
            static bool Confident(float weight) { return weight >= 128.0f / 255.0f - 1e-4f; }
        };

        struct AiStats {
            int fitted = 0, rejected_fit = 0, failed = 0;
            long long points = 0;
            double inference_ms = 0;
        };

        // Optional AI depth of the rebuild after a scan (postproc/rebuild.h): points for the gaps of
        // ARCore's depth. Runs the model on a frame's image, fits its output to the confident ARCore
        // points of the frame and of its neighbours, and returns points (camera frame, w = weight)
        // where ARCore had no confident depth; none if the fit is not good.
        class AiPoints {
        public:
            static std::unique_ptr<AiPoints> Load(const AiOptions& options, std::string* error);
            std::vector<glm::vec4> Get(int index, const std::string& jpeg, int width, int height, const AiFrame& frame,
                                       const std::vector<const AiFrame*>& neighbours);
            const AiStats& Stats() const { return stats_; }

        private:
            AiOptions options_;
            AiStats stats_;
            std::unique_ptr<DepthEstimator> estimator_;
        };
    }
}

#endif
