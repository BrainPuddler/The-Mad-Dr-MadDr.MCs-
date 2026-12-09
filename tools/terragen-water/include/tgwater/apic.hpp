// Local 3D free-surface fluid solver (APIC particles on a MAC grid, pressure
// projection by PCG). CPU reference implementation for fast streams and
// waterfalls in a small window (tens of metres). Renderer-independent.
//
// Domain: axis-aligned box. Floor = terrain (stair-stepped to the grid), side
// walls at x-min, z-min, z-max are solid; x-max and the top are open (particles
// leaving are removed and counted). Water enters through emitters.
// Units: metres, seconds, density 1 (volumes in m3 via particleVolume()).
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
#include "tgwater/hydrology.hpp"

namespace tgw {

struct LocalParams {
    int nx = 48, ny = 32, nz = 24;
    double dx = 0.25;
    Vec3 origin{0, 0, 0};
    int particlesPerCell = 8;
    double cfl = 0.8;
    double maxDt = 1.0 / 120.0;
    int pcgMaxIter = 300;
    double pcgTol = 1e-7;
    double densityCorrection = 0.0;   // 0 = off; fraction of over-density relaxed per step (stops particle clumping / volume gain)
    unsigned seed = 1;
};

struct Emitter {
    int i0, i1, j0, j1, k0, k1;   // inclusive cell box (normally the x-min slab)
    Vec3 vel;                     // emission velocity, m/s
    double dischargeM3s(double dx) const { return vel.x * (j1 - j0 + 1) * (k1 - k0 + 1) * dx * dx; }
};

struct Particle { float x, y, z, vx, vy, vz; float c[9]; };

using TerrainFn = std::function<double(double x, double z)>;   // floor height in world coordinates

class Apic {
public:
    Apic(const LocalParams&, TerrainFn terrain);

    void addEmitter(const Emitter& e) { emit_.push_back(e); emitAcc_.push_back(0); }
    void fillBox(int i0, int i1, int j0, int j1, int k0, int k1, Vec3 vel = {0, 0, 0});

    double step();                  // one CFL-limited step; returns dt
    void run(double seconds);

    double time() const { return t_; }
    long steps() const { return steps_; }
    const std::vector<Particle>& particles() const { return p_; }
    const LocalParams& params() const { return P_; }
    double particleVolume() const { return P_.dx * P_.dx * P_.dx / P_.particlesPerCell; }
    double volume() const { return p_.size() * particleVolume(); }
    double emittedVolume() const { return emitted_ * particleVolume(); }
    double removedVolume() const { return removed_ * particleVolume(); }
    double lastPressureResidual() const { return lastRes_; }
    int lastPcgIterations() const { return lastIt_; }
    double maxSpeed() const;
    // Spray/droplet flag per particle: sparse neighbourhood (<= 2 particles in its cell).
    std::vector<uint8_t> sprayFlags() const;
    // Solid floor top (world y) of column (i,k).
    double floorTop(int i, int k) const { return P_.origin.y + solidCount_[(size_t)k * P_.nx + i] * P_.dx; }

private:
    LocalParams P_; TerrainFn terrain_;
    std::vector<Particle> p_; std::vector<Emitter> emit_;
    std::vector<double> emitAcc_;
    std::vector<int> solidCount_;                 // solid cells per column
    std::vector<uint8_t> type_;                   // 0 air, 1 fluid, 2 solid
    std::vector<int> count_;
    std::vector<double> u_, v_, w_, uw_, vw_, ww_, press_;
    std::vector<uint8_t> uValid_, vValid_, wValid_;
    double t_ = 0, lastRes_ = 0; long steps_ = 0, emitted_ = 0, removed_ = 0; int lastIt_ = 0;
    uint32_t rng_;
    size_t ci(int i, int j, int k) const { return ((size_t)k * P_.ny + j) * P_.nx + i; }
    uint8_t cellType(int i, int j, int k) const;
    double rnd();
    void cull();
    void emit(double dt);
    void classify();
    void particlesToGrid();
    void project(double dt);
    void extrapolate();
    void gridToParticles();
    void advectAndCollide(double dt);
};

class ParticleCacheWriter {   // "TGLP": int32 frames (patched), then per frame: int32 n, pos f32[3n], vel f32[3n], flags u8[n]
public:
    explicit ParticleCacheWriter(const std::string& path);
    ~ParticleCacheWriter();
    void append(const Apic&);
    int frames() const { return n_; }
private:
    std::FILE* f_; int n_ = 0;
};

}  // namespace tgw
