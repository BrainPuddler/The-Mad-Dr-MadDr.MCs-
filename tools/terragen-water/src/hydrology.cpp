#include "tgwater/hydrology.hpp"
#include "tgwater/hydro.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <queue>
#include <stdexcept>
#ifndef M_SQRT2
#define M_SQRT2 1.41421356237309504880
#endif

namespace tgw {

static const int DX[8] = {1, 1, 0, -1, -1, -1, 0, 1};
static const int DY[8] = {0, 1, 1, 1, 0, -1, -1, -1};
static const double DL[8] = {1, M_SQRT2, 1, M_SQRT2, 1, M_SQRT2, 1, M_SQRT2};

HydroResult analyze(const Heightfield& hf, const HydroParams& P) {
    if (hf.w < 3 || hf.h < 3 || hf.z.size() != (size_t)hf.w * hf.h) throw std::runtime_error("heightfield too small or inconsistent");
    const int W = hf.w, H = hf.h; const size_t N = (size_t)W * H;
    HydroResult R; Hydrology& g = R.grid;
    g.w = W; g.h = H; g.cell_m = hf.cell_m;

    // 1. Priority-flood depression filling (Barnes et al. 2014), epsilon variant:
    //    result has no flats/pits, every cell has a strictly lower neighbour.
    const double eps = 1e-5;
    g.filled.assign(N, 0); std::vector<char> seen(N, 0);
    using QI = std::pair<double, size_t>;
    std::priority_queue<QI, std::vector<QI>, std::greater<QI>> pq;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x)
        if (x == 0 || y == 0 || x == W - 1 || y == H - 1) {
            size_t i = (size_t)y * W + x; g.filled[i] = hf.z[i]; seen[i] = 1; pq.push({hf.z[i], i});
        }
    while (!pq.empty()) {
        auto [zc, i] = pq.top(); pq.pop();
        int x = (int)(i % W), y = (int)(i / W);
        for (int d = 0; d < 8; ++d) {
            int nx = x + DX[d], ny = y + DY[d];
            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
            size_t j = (size_t)ny * W + nx; if (seen[j]) continue;
            seen[j] = 1; g.filled[j] = std::max(hf.z[j], zc + eps); pq.push({g.filled[j], j});
        }
    }

    // 2. D8 steepest descent on the filled surface.
    g.dir.assign(N, -1);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        if (x == 0 || y == 0 || x == W - 1 || y == H - 1) continue;  // outlets
        size_t i = (size_t)y * W + x; double best = 0; int bd = -1;
        for (int d = 0; d < 8; ++d) {
            double s = (g.filled[i] - g.filled[(size_t)(y + DY[d]) * W + x + DX[d]]) / DL[d];
            if (s > best) { best = s; bd = d; }
        }
        g.dir[i] = (int8_t)bd;   // bd>=0 guaranteed by epsilon fill
    }
    auto down = [&](size_t i) -> long {
        if (g.dir[i] < 0) return -1;
        return (long)(i + (size_t)((long)DY[g.dir[i]] * W + DX[g.dir[i]]));
    };

    // 3. Flow accumulation + watershed labels (high to low / low to high).
    std::vector<size_t> order(N); std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return g.filled[a] > g.filled[b]; });
    g.acc.assign(N, 1.0);
    for (size_t i : order) { long d = down(i); if (d >= 0) g.acc[(size_t)d] += g.acc[i]; }
    g.watershed.assign(N, -1);
    for (size_t k = N; k-- > 0;) { size_t i = order[k]; long d = down(i); g.watershed[i] = d < 0 ? (int32_t)i : g.watershed[(size_t)d]; }

    // 4. Lakes: connected components of filled-above-terrain cells.
    g.lakeId.assign(N, -1);
    const double cellArea = hf.cell_m * hf.cell_m;
    for (size_t s = 0; s < N; ++s) {
        if (g.lakeId[s] >= 0 || g.filled[s] - hf.z[s] < P.lakeMinDepth_m) continue;
        Lake L{}; L.id = (int)R.lakes.size(); L.level_m = 0; L.spillCell = -1;
        std::vector<size_t> st{s}; g.lakeId[s] = L.id; double maxLevel = -1e300;
        while (!st.empty()) {
            size_t i = st.back(); st.pop_back();
            double dep = g.filled[i] - hf.z[i]; ++L.cells; L.area_m2 += cellArea; L.volume_m3 += dep * cellArea;
            L.maxDepth_m = std::max(L.maxDepth_m, dep); maxLevel = std::max(maxLevel, g.filled[i]);
            int x = (int)(i % W), y = (int)(i / W);
            for (int d = 0; d < 8; ++d) {
                int nx = x + DX[d], ny = y + DY[d]; if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                size_t j = (size_t)ny * W + nx;
                if (g.lakeId[j] < 0 && g.filled[j] - hf.z[j] >= P.lakeMinDepth_m) { g.lakeId[j] = L.id; st.push_back(j); }
            }
        }
        L.level_m = maxLevel;  // flat to within eps*cells
        R.lakes.push_back(L);
    }

    // 5. River segments between heads/confluences.
    const double thr = P.riverMinCells;
    std::vector<int> inCnt(N, 0);
    for (size_t i = 0; i < N; ++i) if (g.acc[i] >= thr) { long d = down(i); if (d >= 0) ++inCnt[(size_t)d]; }
    std::vector<int> segAtStart(N, -1);
    auto world = [&](size_t i) { return Vec3{(double)(i % W) * hf.cell_m, g.filled[i], (double)(i / W) * hf.cell_m}; };
    std::vector<std::vector<size_t>> cells;
    for (size_t i = 0; i < N; ++i) {
        if (g.acc[i] < thr || inCnt[i] == 1) continue;
        std::vector<size_t> path{i}; size_t c = i;
        for (;;) {
            long d = down(c); if (d < 0) break;
            path.push_back((size_t)d); c = (size_t)d;
            if (inCnt[c] >= 2) break;
        }
        if (path.size() < 2) continue;
        segAtStart[i] = (int)cells.size(); cells.push_back(std::move(path));
    }
    for (size_t k = 0; k < cells.size(); ++k) {
        auto& path = cells[k]; RiverSegment s{}; s.id = (int)k;
        for (size_t c : path) s.pts.push_back(world(c));
        double len = 0; for (size_t q = 1; q < path.size(); ++q) {
            double dx = s.pts[q].x - s.pts[q-1].x, dz = s.pts[q].z - s.pts[q-1].z; len += std::hypot(dx, dz);
        }
        s.length_m = len;
        s.discharge_m3s = g.acc[path.back()] * cellArea / 1e6 * P.specificDischarge;
        s.width_m = std::max(0.5, 2.7 * std::sqrt(s.discharge_m3s));    // Leopold-Maddock-style hydraulic geometry
        s.depth_m = std::max(0.1, 0.3 * std::pow(s.discharge_m3s, 0.4));
        s.slope = len > 0 ? (s.pts.front().y - s.pts.back().y) / len : 0;
        long d = down(path.back());
        if (d >= 0 && segAtStart[(size_t)d] >= 0) s.downstream = segAtStart[(size_t)d];
        R.rivers.push_back(std::move(s));
        // Waterfalls: runs of steps steeper than fallSlope.
        const RiverSegment& rs = R.rivers.back(); double run = 0; Vec3 top{}; bool in = false;
        for (size_t q = 1; q <= rs.pts.size(); ++q) {
            bool steep = false;
            if (q < rs.pts.size()) {
                double dl = std::hypot(rs.pts[q].x - rs.pts[q-1].x, rs.pts[q].z - rs.pts[q-1].z);
                steep = dl > 0 && (rs.pts[q-1].y - rs.pts[q].y) / dl >= P.fallSlope;
            }
            if (steep && !in) { in = true; top = rs.pts[q-1]; }
            if (!steep && in) {
                in = false; run = top.y - rs.pts[q-1].y;
                if (run >= 1.0) R.falls.push_back({rs.id, top, run, rs.width_m, rs.discharge_m3s});
            }
        }
    }
    return R;
}

}  // namespace tgw
