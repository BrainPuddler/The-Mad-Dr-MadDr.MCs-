#include "tgwater/hydro.hpp"
#include <algorithm>
#include <cmath>

namespace tgw {
static const double kPi = 3.14159265358979323846;

double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

StreamLook analyzeStream(const StreamSpec& s) {
    const double w = std::max(s.width_m, 0.01), d = std::max(s.depth_m, 0.01);
    const double slope = std::max(s.slope, 1e-5), n = std::max(s.manning_n, 0.005);
    const double area = w * d, perim = w + 2.0 * d, R = area / perim;
    StreamLook o{};
    o.velocity_ms = std::pow(R, 2.0 / 3.0) * std::sqrt(slope) / n;
    o.discharge_m3s = o.velocity_ms * area;
    o.froude = o.velocity_ms / std::sqrt(kGravity * d);
    o.standing_wave_m = 2.0 * kPi * o.velocity_ms * o.velocity_ms / kGravity;
    o.ripple_stretch = 1.0 + 2.5 * std::min(o.froude, 3.0);
    o.foam_amount = clamp01((o.froude - 0.5) / 1.5 * 0.8 + (n - 0.03) / 0.05 * 0.2);
    o.flow_speed_unit = o.velocity_ms;
    return o;
}

FallLook analyzeFall(const FallSpec& f) {
    const double H = std::max(f.height_m, 0.1), W = std::max(f.width_m, 0.1);
    const double Q = std::max(f.discharge_m3s, 0.001);
    FallLook o{};
    o.head_m = std::pow(Q / (1.7 * W), 2.0 / 3.0);
    o.impact_speed_ms = std::sqrt(2.0 * kGravity * H);
    o.fall_time_s = std::sqrt(2.0 * H / kGravity);
    o.sheet_thickness_m = Q / (W * o.impact_speed_ms);
    // A thin sheet falling far tears apart and entrains air.
    o.whiteness = clamp01(1.0 - std::exp(-H / (10.0 * std::max(o.head_m, 0.05))));
    o.streak_length_m = std::min(H, 2.0 + 0.4 * H);
    o.mist_radius_m = 0.6 * std::sqrt(Q * H);
    o.plunge_depth_m = std::min(0.15 * H, 0.5 * std::sqrt(Q));
    return o;
}

LakeLook analyzeLake(const LakeSpec& l) {
    const double U = std::max(l.wind_ms, 0.1), F = std::max(l.fetch_m, 1.0);
    LakeLook o{};
    o.sig_wave_height_m = 0.0016 * U * std::sqrt(F / kGravity);
    o.peak_period_s = 0.286 * std::pow(kGravity * F / (U * U), 1.0 / 3.0) * U / kGravity;
    o.wavelength_m = kGravity * o.peak_period_s * o.peak_period_s / (2.0 * kPi);
    return o;
}

}  // namespace tgw
