#include "tgwater/recipe.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

// NOTE ON NODE/PARAM NAMES
// Class names and parameter names below are written from the author's
// knowledge of Terragen 4 and have NOT been run against a live Terragen 4.8.
// `tgwater --rpc --validate` queries param_names on every created node and
// reports any name Terragen does not recognise, so wrong guesses surface as a
// list rather than as silently missing effects. Fix them here, in one place.

namespace tgw {

std::string fmt(double v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os.precision(6);
    os << v;
    return os.str();
}

static std::string vec3(double x, double y, double z) { return fmt(x) + " " + fmt(y) + " " + fmt(z); }

static NodeSpec fractal(const std::string& name, double sx, double sy, double sz,
                        double feature, unsigned seed, const std::string& note) {
    NodeSpec n;
    n.cls = "power_fractal_shader_v3"; n.name = name; n.note = note;
    n.params = {{"scale", vec3(sx, sy, sz)}, {"feature_scale", fmt(feature)},
                {"seed", std::to_string(seed)}};
    return n;
}

// Flow runs along local +Z for streams/rivers (scale Z large => streaks along flow).
Recipe buildStream(const Options& op) {
    const StreamLook L = analyzeStream(op.stream);
    Recipe r; r.name = "Fast stream";
    char b[160];
    std::snprintf(b, sizeof b, "velocity %.2f m/s, Froude %.2f (%s), discharge %.2f m3/s",
                  L.velocity_ms, L.froude, L.froude > 1 ? "supercritical: standing waves + jumps" : "subcritical",
                  L.discharge_m3s);
    r.report.push_back(b);
    std::snprintf(b, sizeof b, "standing-wave wavelength %.2f m, streak stretch x%.1f, foam %.0f%%",
                  L.standing_wave_m, L.ripple_stretch, L.foam_amount * 100);
    r.report.push_back(b);

    const double lam = std::max(L.standing_wave_m, 0.05);
    r.nodes.push_back(fractal("Stream ripples", lam, lam, lam * L.ripple_stretch, lam * 0.5, op.seed,
        "Displacement: streaks stretched along flow, scaled by standing-wave wavelength"));
    r.nodes.push_back(fractal("Stream chop", lam * 0.2, lam * 0.2, lam * 0.2 * L.ripple_stretch, lam * 0.1,
        op.seed + 1, "Fine high-frequency chop on top of ripples"));
    r.nodes.push_back(fractal("Stream foam mask", lam * 0.5, lam * 0.5, lam * 1.5, lam * 0.25, op.seed + 2,
        "Foam breakup pattern; thresholded by the foam amount"));
    NodeSpec foam; foam.cls = "colour_correct"; foam.name = "Stream foam"; foam.note = "Contrast/threshold on the foam mask";
    foam.params = {{"contrast", fmt(1.0 + 3.0 * L.foam_amount)}, {"brightness", fmt(-0.5 + 0.5 * L.foam_amount)}};
    foam.links = {{"input_node", "Stream foam mask"}};
    r.nodes.push_back(foam);

    NodeSpec w; w.cls = "water_shader"; w.name = "Stream water";
    w.note = "Surface shader: transparent, refractive, displaced by ripples+chop";
    w.params = {{"ripple_scale", fmt(lam)}, {"ripple_amount", fmt(0.15 + 0.35 * std::min(L.froude, 2.0))},
                {"flow_speed", fmt(L.velocity_ms)}, {"flow_direction", "0 0 1"}};
    w.links = {{"displacement_shader", "Stream ripples"}, {"foam_shader", "Stream foam"}};
    r.nodes.push_back(w);
    return r;
}

Recipe buildWaterfall(const Options& op) {
    const FallLook L = analyzeFall(op.fall);
    Recipe r; r.name = "Waterfall";
    char b[200];
    std::snprintf(b, sizeof b, "head over crest %.2f m, impact %.1f m/s, fall time %.2f s, sheet at base %.1f mm",
                  L.head_m, L.impact_speed_ms, L.fall_time_s, L.sheet_thickness_m * 1000);
    r.report.push_back(b);
    std::snprintf(b, sizeof b, "whiteness %.0f%%, streak length %.1f m, mist radius %.1f m, plunge depth %.1f m",
                  L.whiteness * 100, L.streak_length_m, L.mist_radius_m, L.plunge_depth_m);
    r.report.push_back(b);

    const double W = op.fall.width_m, H = op.fall.height_m;
    // Falling sheet: noise stretched hard in -Y (vertical) so it reads as streaks.
    r.nodes.push_back(fractal("Fall streaks", W * 0.08, L.streak_length_m, W * 0.08, W * 0.05, op.seed,
        "Vertical streaks on the falling sheet"));
    r.nodes.push_back(fractal("Fall breakup", W * 0.3, H * 0.5, W * 0.3, W * 0.15, op.seed + 1,
        "Large-scale tearing of the sheet; stronger toward the bottom"));
    NodeSpec white; white.cls = "colour_correct"; white.name = "Fall whitewater";
    white.note = "Maps streaks to opaque white by aeration";
    white.params = {{"contrast", fmt(1.0 + 2.0 * L.whiteness)}, {"brightness", fmt(-0.4 + 0.6 * L.whiteness)}};
    white.links = {{"input_node", "Fall streaks"}};
    r.nodes.push_back(white);

    NodeSpec sheet; sheet.cls = "water_shader"; sheet.name = "Fall water";
    sheet.note = "Falling sheet surface; flow vector points straight down at impact speed";
    sheet.params = {{"flow_speed", fmt(L.impact_speed_ms)}, {"flow_direction", "0 -1 0"},
                    {"ripple_amount", fmt(0.1 + 0.3 * L.whiteness)}};
    sheet.links = {{"displacement_shader", "Fall breakup"}, {"foam_shader", "Fall whitewater"}};
    r.nodes.push_back(sheet);

    r.nodes.push_back(fractal("Plunge turbulence", L.mist_radius_m * 0.4, L.mist_radius_m * 0.4,
        L.mist_radius_m * 0.4, L.mist_radius_m * 0.2, op.seed + 2, "Churning foam in the plunge pool"));
    NodeSpec pool; pool.cls = "water_shader"; pool.name = "Plunge pool";
    pool.note = "Pool surface: chaotic, near-fully foamed around the impact point";
    pool.params = {{"ripple_amount", "0.6"}, {"flow_speed", fmt(L.impact_speed_ms * 0.15)}};
    pool.links = {{"displacement_shader", "Plunge turbulence"}};
    r.nodes.push_back(pool);

    NodeSpec mist; mist.cls = "cloud_layer_v2"; mist.name = "Waterfall mist";
    mist.note = "Spray/mist volume hugging the base; radius from sqrt(Q*H)";
    mist.params = {{"altitude", "0"}, {"depth", fmt(L.mist_radius_m * 0.6)},
                   {"density", fmt(0.2 + 0.6 * L.whiteness)}, {"radius", fmt(L.mist_radius_m)}};
    r.nodes.push_back(mist);
    return r;
}

Recipe buildRiver(const Options& op) {
    Options o = op;
    // Rivers: wider, deeper, smoother unless the user overrode the defaults.
    if (o.stream.width_m == StreamSpec{}.width_m) o.stream.width_m = 30;
    if (o.stream.depth_m == StreamSpec{}.depth_m) o.stream.depth_m = 2.0;
    if (o.stream.slope == StreamSpec{}.slope) o.stream.slope = 0.002;
    if (o.stream.manning_n == StreamSpec{}.manning_n) o.stream.manning_n = 0.035;
    Recipe r = buildStream(o);
    r.name = "River";
    for (auto& n : r.nodes) {
        if (n.name == "Stream water") n.name = "River water";
        for (auto& l : n.links) if (l.second == "Stream water") l.second = "River water";
    }
    return r;
}

Recipe buildLake(const Options& op) {
    const LakeLook L = analyzeLake(op.lake);
    Recipe r; r.name = "Lake";
    char b[160];
    std::snprintf(b, sizeof b, "Hs %.2f m, Tp %.1f s, wavelength %.1f m",
                  L.sig_wave_height_m, L.peak_period_s, L.wavelength_m);
    r.report.push_back(b);
    const double lam = std::max(L.wavelength_m, 0.05);
    r.nodes.push_back(fractal("Lake swell", lam, lam, lam * 1.4, lam * 0.5, op.seed, "Wind-aligned swell"));
    NodeSpec w; w.cls = "water_shader"; w.name = "Lake water";
    w.note = "Calm-to-choppy lake surface";
    w.params = {{"ripple_scale", fmt(lam)}, {"ripple_amount", fmt(std::min(1.0, L.sig_wave_height_m / 1.5))},
                {"flow_speed", "0"}};
    w.links = {{"displacement_shader", "Lake swell"}};
    r.nodes.push_back(w);
    return r;
}

}  // namespace tgw
