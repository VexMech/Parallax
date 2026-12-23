#ifndef POSTPROC_REBUILD_H
#define POSTPROC_REBUILD_H

#include <string>
#include <ml/ai_points.h>

namespace oc {
    class Reconstruction;

    /**
     * The final model after a scan: replays the scan's dataset through Parallax's own engine
     * (engine/) and writes the untextured mesh as OBJ, in the dataset's world frame, as App::Save
     * does. The file is complete or not there at all.
     *
     * Two passes: the first one fuses ARCore's depth; the second one fuses it again with every
     * frame's depth aligned to the first model, and with AI depth in the gaps if `ai` is given.
     * SkipAi() makes a running rebuild go on without the AI depth. The dataset is not changed.
     * False (error set) on failure; the caller then falls back to the mesh of the live scan.
     */
    struct RebuildOptions {
        std::string output;
        float voxel = 0.02f;
        float max_depth = 4.0f;            // "Limit scanning distance"
        const ml::AiOptions* ai = nullptr;
    };
    bool Rebuild(Reconstruction* r, const RebuildOptions& options, std::string* error);

    /** True if there was AI depth to skip. */
    bool SkipAi();
}

#endif
