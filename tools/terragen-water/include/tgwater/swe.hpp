// 2D shallow-water solver, CPU reference implementation. Renderer-independent.
// Scheme: finite volume, hydrostatic reconstruction (Audusse et al. 2004) for a
// well-balanced "lake at rest", HLL fluxes, wet/dry handling, semi-implicit
// Manning friction, CFL-limited explicit time stepping, first-order in space.
// Resolution note: rivers narrower than ~3 cells are NOT resolved; those belong
// to a local solver (see README roadmap). Use this for lakes, wide rivers, floods.
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include "tgwater/hydrology.hpp"

namespace tgw {

enum class Boundary { Open, Wall };

struct SweParams {
    double cfl = 0.5;
    double hMin = 1e-3;          // wet/dry threshold (m)
    double manning_n = 0.035;    // bed roughness
    Boundary boundary = Boundary::Open;
};

struct Source { int x, y; double q_m3s; };   // volumetric inflow into one cell

class Swe {
public:
    Swe(const Heightfield& bed, const SweParams& = {});

    int w() const { return w_; }
    int h() const { return h_; }
    double cell() const { return dx_; }
    double time() const { return t_; }
    long steps() const { return steps_; }

    const std::vector<double>& bed() const { return z_; }
    const std::vector<double>& depth() const { return h0_; }
    std::vector<double> velocityU() const;   // m/s, 0 where dry
    std::vector<double> velocityV() const;
    std::vector<double> froude() const;      // 0 where dry

    void setSources(std::vector<Source> s) { src_ = std::move(s); }
    void fillToLevel(const std::vector<double>& levelPerCell);  // depth = max(0, level - bed)

    double step(double maxDt);               // advance one CFL-limited step, returns dt used
    void run(double seconds);                // advance until time() >= start + seconds

    double totalVolume() const;              // m3 currently on the grid
    double maxSpeed() const;
    double outflowVolume() const { return out_; }   // m3 that left through open boundaries
    double inflowVolume() const { return in_; }     // m3 injected by sources

private:
    int w_, h_; double dx_; SweParams p_;
    std::vector<double> z_, h0_, hu_, hv_, nh_, nhu_, nhv_;
    std::vector<Source> src_;
    double t_ = 0, out_ = 0, in_ = 0; long steps_ = 0;
    double stableDt() const;
};

// Sources from a hydrology run: incremental discharge injected at the head of
// each river segment, so steady-state flow at each segment end matches the
// hydrology discharge (catchment runoff conserved).
std::vector<Source> sourcesFromRivers(const HydroResult&, double cell_m);

// Foam diagnostic 0..1 from Froude number and depth (static; not advected).
std::vector<double> foamMask(const Swe&);

// Streaming frame cache: "TGSW", int32 w,h, double cell, int32 nframes (patched on close),
// then per frame float32 depth[w*h], u[w*h], v[w*h]. Deterministic given identical inputs.
class SweCacheWriter {
public:
    SweCacheWriter(const std::string& path, int w, int h, double cell_m);
    ~SweCacheWriter();
    void append(const Swe&);
    int frames() const { return n_; }
private:
    std::string path_; std::FILE* f_ = nullptr; int n_ = 0, w_, h_;
};

}  // namespace tgw
