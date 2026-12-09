#include "tgwater/swe.hpp"
#include "tgwater/hydro.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace tgw {

namespace {
struct Flux { double h, hn, ht; };

// HLL flux for one interface; normal momentum hn, tangential ht. Wave speeds per Toro (dry-bed aware).
Flux hll(double hL, double hnL, double htL, double hR, double hnR, double htR, double hMin) {
    const double g = kGravity;
    if (hL <= hMin && hR <= hMin) return {0, 0, 0};
    const double uL = hL > hMin ? hnL / hL : 0, uR = hR > hMin ? hnR / hR : 0;
    const double vL = hL > hMin ? htL / hL : 0, vR = hR > hMin ? htR / hR : 0;
    const double cL = std::sqrt(g * hL), cR = std::sqrt(g * hR);
    double sL, sR;
    if (hL <= hMin)      { sL = uR - 2 * cR; sR = uR + cR; }
    else if (hR <= hMin) { sL = uL - cL;     sR = uL + 2 * cL; }
    else {
        const double us = 0.5 * (uL + uR) + cL - cR, cs = 0.5 * (cL + cR) + 0.25 * (uL - uR);
        sL = std::min(uL - cL, us - cs); sR = std::max(uR + cR, us + cs);
    }
    const Flux FL{hnL, hnL * uL + 0.5 * g * hL * hL, hnL * vL}, FR{hnR, hnR * uR + 0.5 * g * hR * hR, hnR * vR};
    if (sL >= 0) return FL;
    if (sR <= 0) return FR;
    const double d = sR - sL, k = sL * sR;
    return {(sR * FL.h - sL * FR.h + k * (hR - hL)) / d,
            (sR * FL.hn - sL * FR.hn + k * (hnR - hnL)) / d,
            (sR * FL.ht - sL * FR.ht + k * (htR - htL)) / d};
}
}  // namespace

Swe::Swe(const Heightfield& bed, const SweParams& p) : w_(bed.w), h_(bed.h), dx_(bed.cell_m), p_(p) {
    if (w_ < 3 || h_ < 3 || bed.z.size() != (size_t)w_ * h_) throw std::runtime_error("bad bed heightfield");
    if (dx_ <= 0 || p.cfl <= 0 || p.cfl > 0.9 || p.hMin <= 0 || p.manning_n < 0) throw std::runtime_error("bad solver parameters");
    z_ = bed.z; const size_t n = z_.size();
    h0_.assign(n, 0); hu_.assign(n, 0); hv_.assign(n, 0); nh_.assign(n, 0); nhu_.assign(n, 0); nhv_.assign(n, 0);
}

void Swe::fillToLevel(const std::vector<double>& level) {
    if (level.size() != z_.size()) throw std::runtime_error("level size mismatch");
    for (size_t i = 0; i < z_.size(); ++i) { h0_[i] = std::max(0.0, level[i] - z_[i]); hu_[i] = hv_[i] = 0; }
}

std::vector<double> Swe::velocityU() const { std::vector<double> r(z_.size(), 0); for (size_t i = 0; i < r.size(); ++i) if (h0_[i] > p_.hMin) r[i] = hu_[i] / h0_[i]; return r; }
std::vector<double> Swe::velocityV() const { std::vector<double> r(z_.size(), 0); for (size_t i = 0; i < r.size(); ++i) if (h0_[i] > p_.hMin) r[i] = hv_[i] / h0_[i]; return r; }
std::vector<double> Swe::froude() const {
    std::vector<double> r(z_.size(), 0);
    for (size_t i = 0; i < r.size(); ++i) if (h0_[i] > p_.hMin) r[i] = std::hypot(hu_[i], hv_[i]) / h0_[i] / std::sqrt(kGravity * h0_[i]);
    return r;
}
double Swe::totalVolume() const { double v = 0; for (double h : h0_) v += h; return v * dx_ * dx_; }
double Swe::maxSpeed() const {
    double m = 0;
    for (size_t i = 0; i < z_.size(); ++i) if (h0_[i] > p_.hMin) m = std::max(m, std::hypot(hu_[i], hv_[i]) / h0_[i]);
    return m;
}

double Swe::stableDt() const {
    double s = 1e-9;
    for (size_t i = 0; i < z_.size(); ++i) {
        if (h0_[i] <= p_.hMin) continue;
        s = std::max(s, (std::fabs(hu_[i]) + std::fabs(hv_[i])) / h0_[i] + 2 * std::sqrt(kGravity * h0_[i]));
    }
    double dt = p_.cfl * dx_ / s;
    // A source may not add more than ~5 cm (or half the cell's depth) in one step; otherwise an
    // all-dry grid (no wave speed to limit dt) would take one huge step and dump a pile into one cell.
    for (const Source& q : src_) {
        if (q.q_m3s <= 0 || q.x < 0 || q.y < 0 || q.x >= w_ || q.y >= h_) continue;
        dt = std::min(dt, (0.05 + 0.5 * h0_[(size_t)q.y * w_ + q.x]) * dx_ * dx_ / q.q_m3s);
    }
    return dt;
}

double Swe::step(double maxDt) {
    const double dt = std::min(stableDt(), maxDt);
    const int W = w_, H = h_; const double hMin = p_.hMin, g = kGravity, inv = dt / dx_;
    nh_ = h0_; nhu_ = hu_; nhv_ = hv_;
    const bool wall = p_.boundary == Boundary::Wall;

    // dir 0: interfaces normal to x, between (i-1,j) and (i,j), i = 0..W.  dir 1: same for y.
    for (int dir = 0; dir < 2; ++dir) {
        const int nI = dir == 0 ? W : H, nJ = dir == 0 ? H : W;
        for (int j = 0; j < nJ; ++j) for (int i = 0; i <= nI; ++i) {
            auto cell = [&](int ii) { return dir == 0 ? (size_t)j * W + ii : (size_t)ii * W + j; };
            const bool hasL = i > 0, hasR = i < nI;
            const size_t L = hasL ? cell(i - 1) : cell(0), R = hasR ? cell(i) : cell(nI - 1);
            auto mn = [&](size_t c) { return dir == 0 ? hu_[c] : hv_[c]; };
            auto mt = [&](size_t c) { return dir == 0 ? hv_[c] : hu_[c]; };
            double zL = z_[L], hL = h0_[L], mnL = mn(L), mtL = mt(L), zR = z_[R], hR = h0_[R], mnR = mn(R), mtR = mt(R);
            if (!hasL) { zL = zR; hL = hR; mnL = wall ? -mnR : mnR; mtL = mtR; }       // ghost on the low side
            if (!hasR) { zR = zL; hR = hL; mnR = wall ? -mnL : mnL; mtR = mtL; }       // ghost on the high side
            const double zs = std::max(zL, zR);
            const double hLs = std::max(0.0, hL + zL - zs), hRs = std::max(0.0, hR + zR - zs);
            auto sc = [&](double h, double hs, double m) { return h > hMin ? m * hs / h : 0.0; };
            const Flux F = hll(hLs, sc(hL, hLs, mnL), sc(hL, hLs, mtL), hRs, sc(hR, hRs, mnR), sc(hR, hRs, mtR), hMin);
            const double pL = 0.5 * g * (hL * hL - hLs * hLs), pR = 0.5 * g * (hR * hR - hRs * hRs);
            auto& NMn = dir == 0 ? nhu_ : nhv_; auto& NMt = dir == 0 ? nhv_ : nhu_;
            if (hasL) { nh_[L] -= inv * F.h; NMn[L] -= inv * (F.hn + pL); NMt[L] -= inv * F.ht; }
            if (hasR) { nh_[R] += inv * F.h; NMn[R] += inv * (F.hn + pR); NMt[R] += inv * F.ht; }
            if (!hasR && !wall) out_ += F.h * dt * dx_;       // leaves via high edge
            if (!hasL && !wall) out_ -= F.h * dt * dx_;       // flux F.h>0 enters from the low edge
        }
    }

    for (const Source& s : src_) {
        if (s.x < 0 || s.y < 0 || s.x >= W || s.y >= H) continue;
        nh_[(size_t)s.y * W + s.x] += s.q_m3s * dt / (dx_ * dx_); in_ += s.q_m3s * dt;
    }
    for (size_t c = 0; c < z_.size(); ++c) {
        if (nh_[c] < 0) nh_[c] = 0;
        if (nh_[c] <= hMin) { nhu_[c] = nhv_[c] = 0; if (nh_[c] < 1e-12) nh_[c] = 0; continue; }
        const double sp = std::hypot(nhu_[c], nhv_[c]) / nh_[c];
        const double f = 1.0 + dt * g * p_.manning_n * p_.manning_n * sp / std::pow(nh_[c], 4.0 / 3.0);
        nhu_[c] /= f; nhv_[c] /= f;
    }
    h0_.swap(nh_); hu_.swap(nhu_); hv_.swap(nhv_);
    t_ += dt; ++steps_;
    return dt;
}

void Swe::run(double seconds) {
    const double end = t_ + seconds;
    while (t_ < end - 1e-12) step(end - t_);
}

std::vector<Source> sourcesFromRivers(const HydroResult& R, double cell_m) {
    std::vector<double> upstream(R.rivers.size(), 0);
    for (const auto& s : R.rivers) if (s.downstream >= 0) upstream[(size_t)s.downstream] += s.discharge_m3s;
    std::vector<Source> out;
    for (const auto& s : R.rivers) {
        const double inc = s.discharge_m3s - upstream[(size_t)s.id];
        if (inc <= 0) continue;
        out.push_back({(int)std::lround(s.pts[0].x / cell_m), (int)std::lround(s.pts[0].z / cell_m), inc});
    }
    return out;
}

std::vector<double> foamMask(const Swe& s) {
    std::vector<double> fr = s.froude(), f(fr.size(), 0); const auto& d = s.depth();
    for (size_t i = 0; i < f.size(); ++i) if (d[i] > 0.02) f[i] = clamp01((fr[i] - 0.5) / 0.8);
    return f;
}

SweCacheWriter::SweCacheWriter(const std::string& path, int w, int h, double cell) : path_(path), w_(w), h_(h) {
    f_ = std::fopen(path.c_str(), "wb"); if (!f_) throw std::runtime_error("cannot write " + path);
    std::fwrite("TGSW", 1, 4, f_); int32_t a[2] = {w, h}; std::fwrite(a, 4, 2, f_);
    std::fwrite(&cell, 8, 1, f_); int32_t z = 0; std::fwrite(&z, 4, 1, f_);
}
void SweCacheWriter::append(const Swe& s) {
    if (s.w() != w_ || s.h() != h_) throw std::runtime_error("cache frame size mismatch");
    std::vector<float> buf; buf.reserve((size_t)w_ * h_);
    for (const auto* v : {&s.depth()}) { buf.assign(v->begin(), v->end()); std::fwrite(buf.data(), 4, buf.size(), f_); }
    for (const auto& v : {s.velocityU(), s.velocityV()}) { buf.assign(v.begin(), v.end()); std::fwrite(buf.data(), 4, buf.size(), f_); }
    ++n_;
}
SweCacheWriter::~SweCacheWriter() {
    if (!f_) return;
    std::fseek(f_, 4 + 8 + 8, SEEK_SET); int32_t n = n_; std::fwrite(&n, 4, 1, f_); std::fclose(f_);
}

}  // namespace tgw
