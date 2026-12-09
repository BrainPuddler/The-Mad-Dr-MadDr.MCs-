// Hydraulics: turns physical inputs (slope, drop height, discharge, wind)
// into the look-driving numbers the node recipes consume.
// Physics parts are standard formulas (Manning, weir, free fall, JONSWAP-ish
// fetch-limited waves). Parts marked HEURISTIC are art-direction curves.
#pragma once

namespace tgw {

constexpr double kGravity = 9.80665;

struct StreamSpec {
    double width_m = 4.0;
    double depth_m = 0.4;
    double slope = 0.08;      // m/m (rise over run); 0.08 = steep mountain stream
    double manning_n = 0.06;  // 0.03 smooth river .. 0.07+ boulder-choked torrent
};

struct StreamLook {
    double velocity_ms;       // Manning mean velocity
    double discharge_m3s;
    double froude;            // >1 supercritical (standing waves, hydraulic jumps)
    double standing_wave_m;   // wavelength of stationary gravity waves: 2*pi*V^2/g
    double ripple_stretch;    // HEURISTIC: streak aspect ratio along flow
    double foam_amount;       // HEURISTIC 0..1, rises with Froude and roughness
    double flow_speed_unit;   // ms per scene unit; scene unit = 1 m
};

struct FallSpec {
    double height_m = 30.0;
    double width_m = 6.0;
    double discharge_m3s = 4.0;
};

struct FallLook {
    double head_m;            // depth over the crest (broad-crested weir, Cd lumped = 1.7)
    double impact_speed_ms;   // sqrt(2 g H), no drag
    double fall_time_s;
    double sheet_thickness_m; // continuity at the base: Q / (W v)
    double whiteness;         // HEURISTIC 0..1, aeration of the falling sheet
    double streak_length_m;   // HEURISTIC: vertical noise stretch
    double mist_radius_m;     // HEURISTIC: spray/mist footprint at the base
    double plunge_depth_m;    // HEURISTIC: pool depth below the impact
};

struct LakeSpec {
    double wind_ms = 6.0;
    double fetch_m = 2000.0;
};

struct LakeLook {
    double sig_wave_height_m;  // Hs ~ 0.0016 U sqrt(F/g)
    double peak_period_s;
    double wavelength_m;       // deep water: g T^2 / 2pi
};

StreamLook analyzeStream(const StreamSpec&);
FallLook   analyzeFall(const FallSpec&);
LakeLook   analyzeLake(const LakeSpec&);

double clamp01(double v);

}  // namespace tgw
