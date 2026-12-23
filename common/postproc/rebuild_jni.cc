// JNI entry points of com.lvonasek.arcore3dscanner.ml.AiDepth.
// Kept out of app.cc: the reconstruction is reached through oc::g_reconstruction (reconstr.cc).
#include <string>
#include <jni.h>

#include <postproc/rebuild.h>
#include <thread/reconstr.h>

namespace oc {
    extern Reconstruction* g_reconstruction;
}

namespace {
    std::string ToString(JNIEnv* env, jstring s) {
        if (!s) return "";
        const char* c = env->GetStringUTFChars(s, nullptr);
        std::string out = c ? c : "";
        if (c) env->ReleaseStringUTFChars(s, c);
        return out;
    }
}

// ai_path null: without AI depth
extern "C" JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_ml_AiDepth_nativeRebuild(JNIEnv* env, jclass, jstring output, jdouble voxel, jdouble max_depth,
                                                            jstring ai_path, jstring name, jstring version, jint kind, jint width,
                                                            jint height, jint prompt_width, jint prompt_height, jboolean fp16) {
    if (!oc::g_reconstruction || !oc::g_reconstruction->dataset)
        return JNI_FALSE;
    oc::ml::AiOptions ai;
    ai.model.path = ToString(env, ai_path);
    ai.model.name = ToString(env, name);
    ai.model.version = ToString(env, version);
    ai.model.kind = kind == 1 ? oc::ml::DepthKind::DEPTH :
                    kind == 2 ? oc::ml::DepthKind::METRIC_PROMPT : oc::ml::DepthKind::DISPARITY;
    ai.model.width = width;
    ai.model.height = height;
    ai.model.prompt_width = prompt_width;
    ai.model.prompt_height = prompt_height;
    ai.model.precision = fp16 ? oc::ml::Precision::FP16 : oc::ml::Precision::FP32;
    oc::RebuildOptions options;
    options.output = ToString(env, output);
    options.voxel = (float)voxel;
    options.max_depth = (float)max_depth;
    options.ai = ai_path ? &ai : nullptr;
    std::string error;
    if (oc::Rebuild(oc::g_reconstruction, options, &error))
        return JNI_TRUE;
    LOGE("Rebuild failed: %s", error.c_str());
    return JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_ml_AiDepth_nativeSkip(JNIEnv*, jclass) {
    return oc::SkipAi() ? JNI_TRUE : JNI_FALSE;
}
