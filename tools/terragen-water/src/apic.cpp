#include "tgwater/apic.hpp"
#include "tgwater/hydro.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace tgw {

namespace {
enum : uint8_t { AIR = 0, FLUID = 1, SOLID = 2 };

inline double bspline(double x) {          // quadratic B-spline, support |x| < 1.5
    x = std::fabs(x);
    if (x < 0.5) return 0.75 - x * x;
    if (x < 1.5) { double t = 1.5 - x; return 0.5 * t * t; }
    return 0.0;
}

struct Comp { int nx, ny, nz; double ox, oy, oz; };   // staggered component: dims and node offset (cells)
}  // namespace

Apic::Apic(const LocalParams& p, TerrainFn terrain) : P_(p), terrain_(std::move(terrain)), rng_(p.seed * 2654435761u + 12345u) {
    if (p.nx < 4 || p.ny < 4 || p.nz < 4 || p.dx <= 0 || p.particlesPerCell < 1 || p.cfl <= 0 || p.maxDt <= 0) throw std::runtime_error("bad local solver parameters");
    const int nx = p.nx, ny = p.ny, nz = p.nz;
    solidCount_.assign((size_t)nx * nz, 0); type_.assign((size_t)nx * ny * nz, AIR); count_.assign(type_.size(), 0);
    for (int k = 0; k < nz; ++k) for (int i = 0; i < nx; ++i) {
        double t = terrain_(p.origin.x + (i + 0.5) * p.dx, p.origin.z + (k + 0.5) * p.dx);
        int J = (int)std::ceil((t - p.origin.y) / p.dx - 0.5); J = std::max(0, std::min(J, ny));
        solidCount_[(size_t)k * nx + i] = J;
    }
    u_.assign((size_t)(nx + 1) * ny * nz, 0); v_.assign((size_t)nx * (ny + 1) * nz, 0); w_.assign((size_t)nx * ny * (nz + 1), 0);
    uw_ = u_; vw_ = v_; ww_ = w_; press_.assign(type_.size(), 0);
    uValid_.assign(u_.size(), 0); vValid_.assign(v_.size(), 0); wValid_.assign(w_.size(), 0);
}

double Apic::rnd() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return (rng_ & 0xffffff) / 16777216.0; }

uint8_t Apic::cellType(int i, int j, int k) const {
    if (i < 0 || j < 0 || k < 0 || k >= P_.nz) return SOLID;
    if (i >= P_.nx || j >= P_.ny) return AIR;
    return type_[ci(i, j, k)];
}

void Apic::fillBox(int i0, int i1, int j0, int j1, int k0, int k1, Vec3 vel) {
    const double dx = P_.dx; const int s = (int)std::ceil(std::cbrt((double)P_.particlesPerCell));
    for (int k = k0; k <= k1; ++k) for (int j = j0; j <= j1; ++j) for (int i = i0; i <= i1; ++i) {
        if (i < 0 || j < 0 || k < 0 || i >= P_.nx || j >= P_.ny || k >= P_.nz || j < solidCount_[(size_t)k * P_.nx + i]) continue;
        int n = 0;
        for (int c = 0; c < s * s * s && n < P_.particlesPerCell; ++c, ++n) {
            Particle q{}; q.x = (float)(P_.origin.x + (i + (c % s + rnd()) / s) * dx);
            q.y = (float)(P_.origin.y + (j + ((c / s) % s + rnd()) / s) * dx);
            q.z = (float)(P_.origin.z + (k + (c / (s * s) + rnd()) / s) * dx);
            q.vx = (float)vel.x; q.vy = (float)vel.y; q.vz = (float)vel.z; p_.push_back(q);
        }
    }
}

double Apic::maxSpeed() const {
    double m = 0; for (const Particle& q : p_) m = std::max(m, (double)std::sqrt(q.vx * q.vx + q.vy * q.vy + q.vz * q.vz)); return m;
}

std::vector<uint8_t> Apic::sprayFlags() const {
    std::vector<int> cnt(type_.size(), 0); const double inv = 1.0 / P_.dx;
    auto cell = [&](const Particle& q, int& i, int& j, int& k) {
        i = (int)std::floor((q.x - P_.origin.x) * inv); j = (int)std::floor((q.y - P_.origin.y) * inv); k = (int)std::floor((q.z - P_.origin.z) * inv);
        return i >= 0 && j >= 0 && k >= 0 && i < P_.nx && j < P_.ny && k < P_.nz; };
    int i, j, k;
    for (const Particle& q : p_) if (cell(q, i, j, k)) ++cnt[ci(i, j, k)];
    std::vector<uint8_t> f(p_.size(), 0);
    for (size_t n = 0; n < p_.size(); ++n) if (cell(p_[n], i, j, k)) f[n] = cnt[ci(i, j, k)] <= 2;
    return f;
}

void Apic::cull() {
    const double xmax = P_.origin.x + P_.nx * P_.dx, ymax = P_.origin.y + P_.ny * P_.dx;
    size_t w = 0;
    for (size_t r = 0; r < p_.size(); ++r) {
        const Particle& q = p_[r];
        if (!(q.x == q.x && q.y == q.y && q.z == q.z) || q.x >= xmax || q.y >= ymax) { ++removed_; continue; }
        p_[w++] = q;
    }
    p_.resize(w);
}

// Flux-based emission: each step injects exactly vel * area * dt of volume, as a thin layer
// just inside the inflow face, so the delivered discharge does not depend on how the grid responds.
void Apic::emit(double dt) {
    const double pv = particleVolume();
    for (size_t n = 0; n < emit_.size(); ++n) {
        const Emitter& e = emit_[n];
        const double speed = std::sqrt(e.vel.x * e.vel.x + e.vel.y * e.vel.y + e.vel.z * e.vel.z);
        if (speed <= 0) continue;
        const int jA = std::max(e.j0, 0), jB = std::min(e.j1, P_.ny - 1), kA = std::max(e.k0, 0), kB = std::min(e.k1, P_.nz - 1);
        if (jA > jB || kA > kB) continue;
        const double area = (double)(jB - jA + 1) * (kB - kA + 1) * P_.dx * P_.dx;
        emitAcc_[n] += e.vel.x * area * dt / pv;
        const double layer = std::max(1e-6, e.vel.x * dt);
        for (; emitAcc_[n] >= 1.0; emitAcc_[n] -= 1.0) {
            Particle q{}; q.x = (float)(P_.origin.x + rnd() * layer);
            q.y = (float)(P_.origin.y + (jA + rnd() * (jB - jA + 1)) * P_.dx); q.z = (float)(P_.origin.z + (kA + rnd() * (kB - kA + 1)) * P_.dx);
            q.vx = (float)e.vel.x; q.vy = (float)e.vel.y; q.vz = (float)e.vel.z; p_.push_back(q); ++emitted_;
        }
    }
}

void Apic::classify() {
    std::fill(count_.begin(), count_.end(), 0);
    const double inv = 1.0 / P_.dx;
    for (const Particle& q : p_) {
        int i = (int)std::floor((q.x - P_.origin.x) * inv), j = (int)std::floor((q.y - P_.origin.y) * inv), k = (int)std::floor((q.z - P_.origin.z) * inv);
        if (i >= 0 && j >= 0 && k >= 0 && i < P_.nx && j < P_.ny && k < P_.nz) ++count_[ci(i, j, k)];
    }
    for (int k = 0; k < P_.nz; ++k) for (int j = 0; j < P_.ny; ++j) for (int i = 0; i < P_.nx; ++i) {
        size_t c = ci(i, j, k);
        type_[c] = j < solidCount_[(size_t)k * P_.nx + i] ? SOLID : (count_[c] > 0 ? FLUID : AIR);
    }
}

// Transfer helper: visits the 3x3x3 quadratic-B-spline stencil of a staggered component.
template <class F>
static inline void stencil(const Comp& cp, const LocalParams& P, double px, double py, double pz, F&& f) {
    const double inv = 1.0 / P.dx;
    const double gx = (px - P.origin.x) * inv - cp.ox, gy = (py - P.origin.y) * inv - cp.oy, gz = (pz - P.origin.z) * inv - cp.oz;
    const int bx = (int)std::floor(gx + 0.5) - 1, by = (int)std::floor(gy + 0.5) - 1, bz = (int)std::floor(gz + 0.5) - 1;
    for (int c = 0; c < 3; ++c) { int k = bz + c; if (k < 0 || k >= cp.nz) continue; double wz = bspline(gz - k);
        for (int b = 0; b < 3; ++b) { int j = by + b; if (j < 0 || j >= cp.ny) continue; double wy = bspline(gy - j);
            for (int a = 0; a < 3; ++a) { int i = bx + a; if (i < 0 || i >= cp.nx) continue; double wx = bspline(gx - i);
                double wgt = wx * wy * wz; if (wgt <= 0) continue;
                f(i, j, k, wgt, P.origin.x + (i + cp.ox) * P.dx - px, P.origin.y + (j + cp.oy) * P.dx - py, P.origin.z + (k + cp.oz) * P.dx - pz);
            } } }
}

void Apic::particlesToGrid() {
    const int nx = P_.nx, ny = P_.ny, nz = P_.nz;
    const Comp cu{nx + 1, ny, nz, 0, .5, .5}, cv{nx, ny + 1, nz, .5, 0, .5}, cw{nx, ny, nz + 1, .5, .5, 0};
    std::fill(u_.begin(), u_.end(), 0); std::fill(v_.begin(), v_.end(), 0); std::fill(w_.begin(), w_.end(), 0);
    std::fill(uw_.begin(), uw_.end(), 0); std::fill(vw_.begin(), vw_.end(), 0); std::fill(ww_.begin(), ww_.end(), 0);
    for (const Particle& q : p_) {
        stencil(cu, P_, q.x, q.y, q.z, [&](int i, int j, int k, double w, double dX, double dY, double dZ) {
            size_t n = ((size_t)k * ny + j) * (nx + 1) + i; u_[n] += w * (q.vx + q.c[0] * dX + q.c[1] * dY + q.c[2] * dZ); uw_[n] += w; });
        stencil(cv, P_, q.x, q.y, q.z, [&](int i, int j, int k, double w, double dX, double dY, double dZ) {
            size_t n = ((size_t)k * (ny + 1) + j) * nx + i; v_[n] += w * (q.vy + q.c[3] * dX + q.c[4] * dY + q.c[5] * dZ); vw_[n] += w; });
        stencil(cw, P_, q.x, q.y, q.z, [&](int i, int j, int k, double w, double dX, double dY, double dZ) {
            size_t n = ((size_t)k * ny + j) * nx + i; w_[n] += w * (q.vz + q.c[6] * dX + q.c[7] * dY + q.c[8] * dZ); ww_[n] += w; });
    }
    auto norm = [](std::vector<double>& a, std::vector<double>& wt, std::vector<uint8_t>& ok) {
        for (size_t n = 0; n < a.size(); ++n) { if (wt[n] > 1e-9) { a[n] /= wt[n]; ok[n] = 1; } else { a[n] = 0; ok[n] = 0; } } };
    norm(u_, uw_, uValid_); norm(v_, vw_, vValid_); norm(w_, ww_, wValid_);
}

void Apic::project(double dt) {
    const int nx = P_.nx, ny = P_.ny, nz = P_.nz; const double dx = P_.dx, g = kGravity;
    auto U = [&](int i, int j, int k) -> double& { return u_[((size_t)k * ny + j) * (nx + 1) + i]; };
    auto V = [&](int i, int j, int k) -> double& { return v_[((size_t)k * (ny + 1) + j) * nx + i]; };
    auto W = [&](int i, int j, int k) -> double& { return w_[((size_t)k * ny + j) * nx + i]; };
    // Gravity on valid vertical faces.
    for (size_t n = 0; n < v_.size(); ++n) if (vValid_[n]) v_[n] -= g * dt;
    // Solid boundary: zero normal velocity on faces touching solid cells.
    for (int k = 0; k < nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i <= nx; ++i)
        if (cellType(i - 1, j, k) == SOLID || cellType(i, j, k) == SOLID) { U(i, j, k) = 0; uValid_[((size_t)k * ny + j) * (nx + 1) + i] = 1; }
    for (int k = 0; k < nz; ++k) for (int j = 0; j <= ny; ++j) for (int i = 0; i < nx; ++i)
        if (cellType(i, j - 1, k) == SOLID || cellType(i, j, k) == SOLID) { V(i, j, k) = 0; vValid_[((size_t)k * (ny + 1) + j) * nx + i] = 1; }
    for (int k = 0; k <= nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i)
        if (cellType(i, j, k - 1) == SOLID || cellType(i, j, k) == SOLID) { W(i, j, k) = 0; wValid_[((size_t)k * ny + j) * nx + i] = 1; }

    // Inflow boundary: the x-min wall faces behind each emitter move at the emitter velocity
    // (a moving solid wall: contributes to divergence, gets no pressure correction).
    for (const Emitter& e : emit_) for (int k = std::max(0, e.k0); k <= std::min(nz - 1, e.k1); ++k) for (int j = std::max(0, e.j0); j <= std::min(ny - 1, e.j1); ++j) {
        if (e.i0 != 0 || j < solidCount_[(size_t)k * nx]) continue;
        U(0, j, k) = e.vel.x; uValid_[((size_t)k * ny + j) * (nx + 1)] = 1; }

    const size_t N = type_.size();
    std::vector<double> b(N, 0), x(N, 0), r(N), z(N), d(N), Ad(N), diag(N, 0);
    std::vector<uint8_t> isF(N, 0);
    for (int k = 0; k < nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        size_t c = ci(i, j, k); if (type_[c] != FLUID) continue; isF[c] = 1;
        double div = (U(i + 1, j, k) - U(i, j, k) + V(i, j + 1, k) - V(i, j, k) + W(i, j, k + 1) - W(i, j, k)) / dx;
        const double rho = (double)count_[c] / P_.particlesPerCell;
        const double target = P_.densityCorrection * std::min(1.0, std::max(0.0, rho - 1.0)) / dt;   // expand over-dense cells
        b[c] = -dx * dx / dt * (div - target);
        int dg = 0; const int o[6][3] = {{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
        for (auto& q : o) if (cellType(i + q[0], j + q[1], k + q[2]) != SOLID) ++dg;
        diag[c] = dg;
    }
    auto matvec = [&](const std::vector<double>& in, std::vector<double>& out) {
        for (int k = 0; k < nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
            size_t c = ci(i, j, k); if (!isF[c]) { out[c] = 0; continue; }
            double s = diag[c] * in[c]; const int o[6][3] = {{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
            for (auto& q : o) { int a = i + q[0], bb = j + q[1], cc = k + q[2];
                if (a >= 0 && bb >= 0 && cc >= 0 && a < nx && bb < ny && cc < nz && isF[ci(a, bb, cc)]) s -= in[ci(a, bb, cc)]; }
            out[c] = s; } };
    double bn = 0; for (size_t c = 0; c < N; ++c) if (isF[c]) bn += b[c] * b[c];
    lastIt_ = 0; lastRes_ = 0;
    if (bn > 0) {
        for (size_t c = 0; c < N; ++c) { r[c] = isF[c] ? b[c] : 0; z[c] = isF[c] && diag[c] > 0 ? r[c] / diag[c] : 0; d[c] = z[c]; }
        double rz = 0; for (size_t c = 0; c < N; ++c) rz += r[c] * z[c];
        const double tol2 = P_.pcgTol * P_.pcgTol * bn;
        int it = 0;
        for (; it < P_.pcgMaxIter; ++it) {
            double rr = 0; for (size_t c = 0; c < N; ++c) rr += r[c] * r[c];
            if (rr <= tol2) break;
            matvec(d, Ad); double dAd = 0; for (size_t c = 0; c < N; ++c) dAd += d[c] * Ad[c];
            if (dAd <= 0) break;
            double al = rz / dAd; for (size_t c = 0; c < N; ++c) { x[c] += al * d[c]; r[c] -= al * Ad[c]; }
            double rz2 = 0; for (size_t c = 0; c < N; ++c) { z[c] = isF[c] && diag[c] > 0 ? r[c] / diag[c] : 0; rz2 += r[c] * z[c]; }
            double be = rz2 / rz; rz = rz2; for (size_t c = 0; c < N; ++c) d[c] = z[c] + be * d[c];
        }
        double rr = 0; for (size_t c = 0; c < N; ++c) rr += r[c] * r[c];
        lastIt_ = it; lastRes_ = std::sqrt(rr / bn);
    }
    press_ = x;
    auto Pp = [&](int i, int j, int k) { return (i >= 0 && j >= 0 && k >= 0 && i < nx && j < ny && k < nz && isF[ci(i, j, k)]) ? press_[ci(i, j, k)] : 0.0; };
    auto touchesFluid = [&](int i0, int j0, int k0, int i1, int j1, int k1) {
        return (i0 >= 0 && j0 >= 0 && k0 >= 0 && i0 < nx && j0 < ny && k0 < nz && isF[ci(i0, j0, k0)]) || (i1 >= 0 && j1 >= 0 && k1 >= 0 && i1 < nx && j1 < ny && k1 < nz && isF[ci(i1, j1, k1)]); };
    const double s = dt / dx;
    for (int k = 0; k < nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i <= nx; ++i) {
        if (cellType(i - 1, j, k) == SOLID || cellType(i, j, k) == SOLID || !touchesFluid(i - 1, j, k, i, j, k)) continue;
        U(i, j, k) -= s * (Pp(i, j, k) - Pp(i - 1, j, k)); uValid_[((size_t)k * ny + j) * (nx + 1) + i] = 1; }
    for (int k = 0; k < nz; ++k) for (int j = 0; j <= ny; ++j) for (int i = 0; i < nx; ++i) {
        if (cellType(i, j - 1, k) == SOLID || cellType(i, j, k) == SOLID || !touchesFluid(i, j - 1, k, i, j, k)) continue;
        V(i, j, k) -= s * (Pp(i, j, k) - Pp(i, j - 1, k)); vValid_[((size_t)k * (ny + 1) + j) * nx + i] = 1; }
    for (int k = 0; k <= nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
        if (cellType(i, j, k - 1) == SOLID || cellType(i, j, k) == SOLID || !touchesFluid(i, j, k - 1, i, j, k)) continue;
        W(i, j, k) -= s * (Pp(i, j, k) - Pp(i, j, k - 1)); wValid_[((size_t)k * ny + j) * nx + i] = 1; }
}

void Apic::extrapolate() {
    const int nx = P_.nx, ny = P_.ny, nz = P_.nz;
    auto sweep = [&](std::vector<double>& a, std::vector<uint8_t>& ok, int sx, int sy, int sz) {
        for (int layer = 0; layer < 3; ++layer) {
            std::vector<uint8_t> nok = ok; std::vector<double> na = a;
            for (int k = 0; k < sz; ++k) for (int j = 0; j < sy; ++j) for (int i = 0; i < sx; ++i) {
                size_t n = ((size_t)k * sy + j) * sx + i; if (ok[n]) continue;
                double s = 0; int c = 0; const int o[6][3] = {{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}};
                for (auto& q : o) { int ii = i + q[0], jj = j + q[1], kk = k + q[2];
                    if (ii < 0 || jj < 0 || kk < 0 || ii >= sx || jj >= sy || kk >= sz) continue;
                    size_t m = ((size_t)kk * sy + jj) * sx + ii; if (ok[m]) { s += a[m]; ++c; } }
                if (c) { na[n] = s / c; nok[n] = 1; } }
            a.swap(na); ok.swap(nok);
        } };
    sweep(u_, uValid_, nx + 1, ny, nz); sweep(v_, vValid_, nx, ny + 1, nz); sweep(w_, wValid_, nx, ny, nz + 1);
}

void Apic::gridToParticles() {
    const int nx = P_.nx, ny = P_.ny, nz = P_.nz; const double dinv = 4.0 / (P_.dx * P_.dx);
    const Comp cu{nx + 1, ny, nz, 0, .5, .5}, cv{nx, ny + 1, nz, .5, 0, .5}, cw{nx, ny, nz + 1, .5, .5, 0};
    for (Particle& q : p_) {
        double vel[3] = {0, 0, 0}, C[9] = {0};
        auto go = [&](const Comp& cp, const std::vector<double>& a, int comp, int sx, int sy) {
            double v = 0, c0 = 0, c1 = 0, c2 = 0;
            stencil(cp, P_, q.x, q.y, q.z, [&](int i, int j, int k, double w, double dX, double dY, double dZ) {
                double val = a[((size_t)k * sy + j) * sx + i]; v += w * val; c0 += w * val * dX; c1 += w * val * dY; c2 += w * val * dZ; });
            vel[comp] = v; C[comp * 3] = dinv * c0; C[comp * 3 + 1] = dinv * c1; C[comp * 3 + 2] = dinv * c2; };
        go(cu, u_, 0, nx + 1, ny); go(cv, v_, 1, nx, ny + 1); go(cw, w_, 2, nx, ny);
        q.vx = (float)vel[0]; q.vy = (float)vel[1]; q.vz = (float)vel[2]; for (int n = 0; n < 9; ++n) q.c[n] = (float)C[n];
    }
}

void Apic::advectAndCollide(double dt) {
    const double x0 = P_.origin.x, z0 = P_.origin.z, dx = P_.dx, y0 = P_.origin.y;
    const double zMax = z0 + P_.nz * dx; const double eps = 1e-4 * dx;
    auto colIdx = [&](double x, double z, int& i, int& k) { i = (int)std::floor((x - x0) / dx); k = (int)std::floor((z - z0) / dx); i = std::max(0, std::min(i, P_.nx - 1)); k = std::max(0, std::min(k, P_.nz - 1)); };
    for (Particle& q : p_) {
        double ox = q.x, oz = q.z, nx_ = q.x + dt * q.vx, ny_ = q.y + dt * q.vy, nz_ = q.z + dt * q.vz;
        if (nx_ < x0 + eps) { nx_ = x0 + eps; q.vx = std::max(0.0f, q.vx); }
        if (nz_ < z0 + eps) { nz_ = z0 + eps; q.vz = std::max(0.0f, q.vz); }
        if (nz_ > zMax - eps) { nz_ = zMax - eps; q.vz = std::min(0.0f, q.vz); }
        int i, k; double bx = nx_, bz = nz_;
        if (nx_ < x0 + P_.nx * dx) {            // still inside in x (otherwise it will be culled)
            colIdx(nx_, nz_, i, k);
            double top = floorTop(i, k);
            if (top - ny_ > dx) {               // would climb a step taller than a cell: treat as a wall
                int i2, k2; colIdx(nx_, oz, i2, k2); bool okX = floorTop(i2, k2) - ny_ <= dx;
                int i3, k3; colIdx(ox, nz_, i3, k3); bool okZ = floorTop(i3, k3) - ny_ <= dx;
                bx = okX ? nx_ : ox; bz = okZ ? nz_ : oz;
                if (!okX) q.vx = 0;
                if (!okZ) q.vz = 0;
            }
        }
        q.x = (float)bx; q.z = (float)bz; q.y = (float)ny_;
        if (q.x < P_.origin.x + P_.nx * dx) { colIdx(q.x, q.z, i, k); double top = floorTop(i, k); if (q.y < top + eps) { q.y = (float)(top + eps); if (q.vy < 0) q.vy = 0; } }
        else if (q.y < y0 + eps) q.y = (float)(y0 + eps);
    }
}

double Apic::step() {
    cull();
    double vmax = std::max(maxSpeed(), 0.05);
    for (const Emitter& e : emit_) vmax = std::max(vmax, std::fabs(e.vel.x) + std::fabs(e.vel.y) + std::fabs(e.vel.z));
    const double dt = std::min(P_.maxDt, P_.cfl * P_.dx / vmax);
    emit(dt);
    classify();
    particlesToGrid();
    project(dt);
    extrapolate();
    gridToParticles();
    advectAndCollide(dt);
    t_ += dt; ++steps_;
    return dt;
}

void Apic::run(double seconds) { const double end = t_ + seconds; while (t_ < end - 1e-12) step(); }

ParticleCacheWriter::ParticleCacheWriter(const std::string& path) {
    f_ = std::fopen(path.c_str(), "wb"); if (!f_) throw std::runtime_error("cannot write " + path);
    std::fwrite("TGLP", 1, 4, f_); int32_t z = 0; std::fwrite(&z, 4, 1, f_);
}
void ParticleCacheWriter::append(const Apic& s) {
    const auto& p = s.particles(); int32_t n = (int32_t)p.size(); std::fwrite(&n, 4, 1, f_);
    std::vector<float> a(3 * (size_t)n);
    for (int i = 0; i < n; ++i) { a[3*i] = p[i].x; a[3*i+1] = p[i].y; a[3*i+2] = p[i].z; } std::fwrite(a.data(), 4, a.size(), f_);
    for (int i = 0; i < n; ++i) { a[3*i] = p[i].vx; a[3*i+1] = p[i].vy; a[3*i+2] = p[i].vz; } std::fwrite(a.data(), 4, a.size(), f_);
    auto fl = s.sprayFlags(); std::fwrite(fl.data(), 1, fl.size(), f_); ++n_;
}
ParticleCacheWriter::~ParticleCacheWriter() { if (f_) { std::fseek(f_, 4, SEEK_SET); int32_t n = n_; std::fwrite(&n, 4, 1, f_); std::fclose(f_); } }

}  // namespace tgw
