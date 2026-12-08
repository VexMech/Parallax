// Instantiates the supereight2 code paths an app integration would use, so the Android compile
// check builds and links them (templates are only compiled when used): colour TSDF single- and
// multi-resolution maps, depth + colour integration with a pinhole camera, the updated-octant
// list (for incremental meshing) and full meshing.
#include <se/supereight.hpp>

template<se::Res ResT>
static size_t probe(const float* depth_m, int w, int h, const unsigned char* rgb, int cw, int ch,
                    const float* K, const float* cK, const float* T_WC16) {
    typedef se::TSDFColMap<ResT> MapType;
    typename MapType::Config mc;
    mc.dim = Eigen::Vector3f::Constant(8.f);
    mc.res = 0.01f;
    typename MapType::DataType::Config dc;
    dc.field.truncation_boundary_factor = 3;
    MapType map(mc, dc);
    se::PinholeCamera::Config sc;
    sc.width = w; sc.height = h; sc.fx = K[0]; sc.fy = K[1]; sc.cx = K[2]; sc.cy = K[3];
    se::PinholeCamera::Config cc;
    cc.width = cw; cc.height = ch; cc.fx = cK[0]; cc.fy = cK[1]; cc.cx = cK[2]; cc.cy = cK[3];
    const se::PinholeCamera sensor(sc), colour_sensor(cc);
    se::Image<float> depth(w, h);
    std::copy(depth_m, depth_m + w * h, depth.data());
    se::Image<se::RGB> colour(cw, ch);
    for (int i = 0; i < cw * ch; ++i) colour.data()[i] = se::RGB{rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]};
    Eigen::Matrix4f M = Eigen::Map<const Eigen::Matrix4f>(T_WC16);
    Eigen::Isometry3f T(M);
    se::MapIntegrator integrator(map);
    std::unordered_set<const se::OctantBase*> updated;
    integrator.integrateDepth(0, se::Measurements{se::Measurement{depth, sensor, T},
                                                  se::Measurement{colour, colour_sensor, T}}, &updated);
    return map.mesh().size() + updated.size();
}

extern "C" size_t se2_probe(int multi, const float* depth, int w, int h, const unsigned char* rgb,
                            int cw, int ch, const float* K, const float* cK, const float* T) {
    return multi ? probe<se::Res::Multi>(depth, w, h, rgb, cw, ch, K, cK, T)
                 : probe<se::Res::Single>(depth, w, h, rgb, cw, ch, K, cK, T);
}
