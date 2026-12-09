#include "tgwater/surface.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>

namespace tgw {

namespace {
const double kPi = 3.14159265358979323846;

struct Field {
    int nx, ny, nz; double ds; Vec3 o; std::vector<float> f;
    size_t idx(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
};

double bulkValue(const LocalParams& d, double R) {   // field value inside uniformly seeded fluid
    const double density = d.particlesPerCell / (d.dx * d.dx * d.dx);
    return density * 4.0 * kPi * R * R * R * 16.0 / 315.0;
}

Field splat(const std::vector<Particle>& ps, const LocalParams& d, const SurfaceParams& sp, double R) {
    Field F; F.ds = sp.cell; F.o = d.origin;
    F.nx = (int)std::ceil(d.nx * d.dx / F.ds) + 1; F.ny = (int)std::ceil(d.ny * d.dx / F.ds) + 1; F.nz = (int)std::ceil(d.nz * d.dx / F.ds) + 1;
    F.f.assign((size_t)F.nx * F.ny * F.nz, 0.f);
    const double inv = 1.0 / F.ds, R2 = R * R; const int reach = (int)std::ceil(R * inv);
    for (const Particle& p : ps) {
        const int ci = (int)std::lround((p.x - F.o.x) * inv), cj = (int)std::lround((p.y - F.o.y) * inv), ck = (int)std::lround((p.z - F.o.z) * inv);
        for (int k = std::max(0, ck - reach); k <= std::min(F.nz - 1, ck + reach); ++k) {
            const double dz = F.o.z + k * F.ds - p.z;
            for (int j = std::max(0, cj - reach); j <= std::min(F.ny - 1, cj + reach); ++j) {
                const double dy = F.o.y + j * F.ds - p.y;
                for (int i = std::max(0, ci - reach); i <= std::min(F.nx - 1, ci + reach); ++i) {
                    const double dxx = F.o.x + i * F.ds - p.x, s2 = (dxx * dxx + dy * dy + dz * dz) / R2;
                    if (s2 >= 1) continue;
                    const double t = 1 - s2;
                    F.f[F.idx(i, j, k)] += (float)(t * t * t);
                }
            }
        }
    }
    return F;
}
}  // namespace

TriMesh reconstructSurface(const std::vector<Particle>& ps, const LocalParams& d, const SurfaceParams& sp) {
    TriMesh m; if (ps.empty()) return m;
    const double R = sp.radiusScale * d.dx, iso = sp.isoFraction * bulkValue(d, R);
    Field F = splat(ps, d, sp, R);
    // Cube corners and a 6-tet split sharing the 0-6 diagonal.
    static const int C[8][3] = {{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}};
    static const int T[6][4] = {{0,5,1,6},{0,1,2,6},{0,2,3,6},{0,3,7,6},{0,7,4,6},{0,4,5,6}};
    std::unordered_map<unsigned long long, int> edgeVert;
    auto vid = [&](int a, int b, int c) { return ((size_t)c * F.ny + b) * F.nx + a; };
    auto edge = [&](size_t n0, size_t n1, const Vec3& p0, const Vec3& p1, double f0, double f1) {
        if (n0 > n1) { std::swap(n0, n1); }
        unsigned long long key = (unsigned long long)n0 * (unsigned long long)F.f.size() + n1;
        auto it = edgeVert.find(key); if (it != edgeVert.end()) return it->second;
        double t = (iso - f0) / (f1 - f0);
        // p0/p1 may have been swapped by caller ordering; handled by passing matching f.
        Vec3 p{p0.x + t * (p1.x - p0.x), p0.y + t * (p1.y - p0.y), p0.z + t * (p1.z - p0.z)};
        int id = (int)m.v.size(); m.v.push_back(p); edgeVert[key] = id; return id; };
    for (int k = 0; k + 1 < F.nz; ++k) for (int j = 0; j + 1 < F.ny; ++j) for (int i = 0; i + 1 < F.nx; ++i) {
        double fv[8]; size_t nid[8]; Vec3 pv[8]; bool any = false, all = true;
        for (int c = 0; c < 8; ++c) {
            int a = i + C[c][0], b = j + C[c][1], cc = k + C[c][2]; nid[c] = vid(a, b, cc); fv[c] = F.f[nid[c]];
            pv[c] = {F.o.x + a * F.ds, F.o.y + b * F.ds, F.o.z + cc * F.ds};
            if (fv[c] >= iso) any = true; else all = false;
        }
        if (!any || all) continue;
        for (const auto& t : T) {
            int in[4], out[4], ni = 0, no = 0;
            for (int q = 0; q < 4; ++q) (fv[t[q]] >= iso ? in[ni++] : out[no++]) = t[q];
            if (ni == 0 || ni == 4) continue;
            auto E = [&](int a, int b) { return edge(nid[a], nid[b], pv[a], pv[b], fv[a], fv[b]); };
            // NB: edge() interpolates from its first point; keep a<->b order consistent with n0<=n1 by recomputing.
            auto Eo = [&](int a, int b) { if (nid[a] > nid[b]) std::swap(a, b); return E(a, b); };
            int tri[2][3]; int nt = 0;
            if (ni == 1) { tri[0][0] = Eo(in[0], out[0]); tri[0][1] = Eo(in[0], out[1]); tri[0][2] = Eo(in[0], out[2]); nt = 1; }
            else if (ni == 3) { tri[0][0] = Eo(out[0], in[0]); tri[0][1] = Eo(out[0], in[1]); tri[0][2] = Eo(out[0], in[2]); nt = 1; }
            else { int ac = Eo(in[0], out[0]), ad = Eo(in[0], out[1]), bd = Eo(in[1], out[1]), bc = Eo(in[1], out[0]);
                   tri[0][0] = ac; tri[0][1] = ad; tri[0][2] = bd; tri[1][0] = ac; tri[1][1] = bd; tri[1][2] = bc; nt = 2; }
            Vec3 ci{0, 0, 0}, co{0, 0, 0};
            for (int q = 0; q < ni; ++q) { ci.x += pv[in[q]].x / ni; ci.y += pv[in[q]].y / ni; ci.z += pv[in[q]].z / ni; }
            for (int q = 0; q < no; ++q) { co.x += pv[out[q]].x / no; co.y += pv[out[q]].y / no; co.z += pv[out[q]].z / no; }
            for (int n = 0; n < nt; ++n) {
                const Vec3 &a = m.v[tri[n][0]], &b = m.v[tri[n][1]], &c = m.v[tri[n][2]];
                const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z}, e2{c.x - a.x, c.y - a.y, c.z - a.z};
                const Vec3 nrm{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
                const bool outward = nrm.x * (co.x - ci.x) + nrm.y * (co.y - ci.y) + nrm.z * (co.z - ci.z) > 0;
                if (tri[n][0] == tri[n][1] || tri[n][1] == tri[n][2] || tri[n][0] == tri[n][2]) continue;
                m.tri.push_back(tri[n][0]); m.tri.push_back(outward ? tri[n][1] : tri[n][2]); m.tri.push_back(outward ? tri[n][2] : tri[n][1]);
            }
        }
    }
    // Taubin smoothing (lambda|mu): removes the stair/blob texture without net shrinkage.
    if (sp.smoothIters > 0 && !m.v.empty()) {
        std::vector<std::vector<int>> adj(m.v.size());
        for (size_t t = 0; t + 2 < m.tri.size(); t += 3) for (int e = 0; e < 3; ++e) { int a = m.tri[t + e], b = m.tri[t + (e + 1) % 3]; adj[a].push_back(b); adj[b].push_back(a); }
        for (auto& a : adj) { std::sort(a.begin(), a.end()); a.erase(std::unique(a.begin(), a.end()), a.end()); }
        auto pass = [&](double lam) { std::vector<Vec3> nv = m.v;
            for (size_t i = 0; i < m.v.size(); ++i) { if (adj[i].empty()) continue; Vec3 s{0, 0, 0};
                for (int j : adj[i]) { s.x += m.v[j].x; s.y += m.v[j].y; s.z += m.v[j].z; } double n = (double)adj[i].size();
                nv[i] = {m.v[i].x + lam * (s.x / n - m.v[i].x), m.v[i].y + lam * (s.y / n - m.v[i].y), m.v[i].z + lam * (s.z / n - m.v[i].z)}; }
            m.v.swap(nv); };
        for (int it = 0; it < sp.smoothIters; ++it) { pass(0.5); pass(-0.53); }
    }
    return m;
}

ColumnSurface columnSurface(const std::vector<Particle>& ps, const LocalParams& d, const TerrainFn& floorFn, const SurfaceParams& sp) {
    ColumnSurface cs; cs.ds = sp.cell; cs.origin = d.origin;
    const double R = sp.radiusScale * d.dx, iso = sp.isoFraction * bulkValue(d, R);
    Field F = splat(ps, d, sp, R);
    cs.gx = F.nx; cs.gz = F.nz; cs.y.assign((size_t)cs.gx * cs.gz, 0); cs.wet.assign(cs.y.size(), 0);
    for (int k = 0; k < F.nz; ++k) for (int i = 0; i < F.nx; ++i) {
        const double fl = floorFn(F.o.x + i * F.ds, F.o.z + k * F.ds);
        double y = fl; uint8_t wet = 0;
        for (int j = F.ny - 1; j >= 0; --j) {
            const double fj = F.f[F.idx(i, j, k)];
            if (fj >= iso) {
                double yj = F.o.y + j * F.ds;
                if (j + 1 < F.ny) { const double fu = F.f[F.idx(i, j + 1, k)]; if (fu < iso && fj > fu) yj += F.ds * (fj - iso) / (fj - fu); }
                if (yj > fl + 1e-9) { y = yj; wet = 1; }
                break;
            }
        }
        cs.y[(size_t)k * cs.gx + i] = y; cs.wet[(size_t)k * cs.gx + i] = wet;
    }
    return cs;
}

std::vector<Vec3> columnVertices(const ColumnSurface& c) {
    std::vector<Vec3> v; v.reserve(c.y.size());
    for (int k = 0; k < c.gz; ++k) for (int i = 0; i < c.gx; ++i) v.push_back({c.origin.x + i * c.ds, c.y[(size_t)k * c.gx + i], c.origin.z + k * c.ds});
    return v;
}

Mesh columnMesh(const ColumnSurface& c) {
    Mesh m; m.v = columnVertices(c); m.flowParam.assign(m.v.size(), 0);
    for (int k = 0; k + 1 < c.gz; ++k) for (int i = 0; i + 1 < c.gx; ++i) {
        int a = k * c.gx + i; for (int q : {a, a + c.gx, a + 1, a + 1, a + c.gx, a + c.gx + 1}) m.tri.push_back(q); }
    return m;
}

double meshVolume(const TriMesh& m) {
    double v = 0;
    for (size_t t = 0; t + 2 < m.tri.size(); t += 3) {
        const Vec3 &a = m.v[m.tri[t]], &b = m.v[m.tri[t + 1]], &c = m.v[m.tri[t + 2]];
        v += (a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x)) / 6.0;
    }
    return v;
}

bool meshIsClosed(const TriMesh& m) {
    std::map<std::pair<int, int>, int> cnt;
    for (size_t t = 0; t + 2 < m.tri.size(); t += 3) for (int e = 0; e < 3; ++e) { int a = m.tri[t + e], b = m.tri[t + (e + 1) % 3]; ++cnt[{std::min(a, b), std::max(a, b)}]; }
    for (auto& kv : cnt) if (kv.second != 2) return false;
    return !cnt.empty();
}

}  // namespace tgw
