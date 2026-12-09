#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include "tgwater/apic.hpp"
#include "tgwater/hydro.hpp"
#include "tgwater/hydrology.hpp"
#include "tgwater/surface.hpp"

using namespace tgw;
namespace fs = std::filesystem;

static void usage() {
    std::puts(
"tgwater-local: APIC particle solver for fast streams and waterfalls (local window)\n\n"
"usage: tgwater-local <fall|stream> [key=value ...] [--out DIR] [--seconds T] [--fps F] [--dx M]\n\n"
"fall keys:   height=6 width=3 flow=2      drop (m), channel width (m), discharge (m3/s); pool=0.6 (lip height, m)\n"
"stream keys: slope=0.12 width=2 depth=0.3 n=0.06   (same meaning as tgwater stream; inflow speed from Manning)\n"
"  --mesh-every N     also write a welded triangle mesh (OBJ) every Nth frame to DIR/mesh/ (0 = off)\n"
"  --column-mdd       also write DIR/surface.mdd + surface.obj: fixed-topology top-surface (streams/pools only)\n"
"  --surf-cell M      surface grid spacing in m (default dx/2)\n"
"writes: water.tglp (particle cache) sideview.ppm summary.txt");
}

static double hash2(int x, int z) { unsigned h = (unsigned)x * 73856093u ^ (unsigned)z * 19349663u; h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15; return (h & 0xffff) / 65535.0; }

int main(int argc, char** argv) {
    if (argc < 2) { usage(); return 2; }
    const std::string mode = argv[1];
    if (mode != "fall" && mode != "stream") { usage(); return mode == "-h" || mode == "--help" ? 0 : 2; }
    double height = 6, width = 3, flow = 2, pool = 0.6, slope = 0.12, depth = 0.3, n = 0.06, seconds = 8, fps = 24, dx = 0.25; std::string out = "local_out"; int meshEvery = 0; bool columnMdd = false; double surfCell = 0;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() -> double { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); } return std::atof(argv[++i]); };
        if (a == "--out") { if (i + 1 >= argc) return 2; out = argv[++i]; }
        else if (a == "--mesh-every") meshEvery = (int)val(); else if (a == "--column-mdd") columnMdd = true; else if (a == "--surf-cell") surfCell = val();
        else if (a == "--seconds") seconds = val(); else if (a == "--fps") fps = val(); else if (a == "--dx") dx = val();
        else if (a.find('=') != std::string::npos) {
            std::string k = a.substr(0, a.find('=')); double v = std::atof(a.c_str() + a.find('=') + 1);
            if (k == "height") height = v; else if (k == "width") width = v; else if (k == "flow") flow = v; else if (k == "pool") pool = v;
            else if (k == "slope") slope = v; else if (k == "depth") depth = v; else if (k == "n") n = v;
            else { std::fprintf(stderr, "unknown key '%s'\n", k.c_str()); return 2; }
        } else { usage(); return 2; }
    }
    if (dx <= 0.01 || seconds <= 0 || fps <= 0 || width <= 0 || height <= 0 || flow <= 0 || depth <= 0 || slope <= 0) { std::fprintf(stderr, "all numeric inputs must be positive (dx >= 0.01)\n"); return 2; }
    try {
        const double Lx = 12.0;
        LocalParams P; P.dx = dx; P.nx = (int)std::ceil(Lx / dx); P.nz = std::max(4, (int)std::ceil(width / dx));
        TerrainFn terrain; Emitter em{}; double inflowDepth, inflowSpeed;
        if (mode == "fall") {
            const double ledgeEnd = 3.0, lipStart = Lx - 1.0;
            P.ny = (int)std::ceil((height + 3.5) / dx);
            terrain = [=](double x, double) { return x < ledgeEnd ? height : (x > lipStart ? pool : 0.0); };
            inflowDepth = std::max(2 * dx, std::cbrt((flow / width) * (flow / width) / kGravity)); inflowSpeed = flow / (width * inflowDepth);   // critical depth: what a free brink delivers
            P.origin = {0, 0, 0};
            em = {0, 0, (int)std::floor(height / dx), (int)std::floor(height / dx) + (int)std::ceil(inflowDepth / dx) - 1, 0, P.nz - 1, {inflowSpeed, 0, 0}};
        } else {
            P.ny = (int)std::ceil((slope * Lx + 3.0) / dx);
            const double nn = n; (void)nn;
            terrain = [=](double x, double z) { return slope * (Lx - x) + 0.35 * hash2((int)std::floor(x / 1.2), (int)std::floor(z / 1.2)) * (x > 2 ? 1 : 0); };
            StreamSpec ss; ss.width_m = width; ss.depth_m = depth; ss.slope = slope; ss.manning_n = n;
            inflowDepth = depth; inflowSpeed = analyzeStream(ss).velocity_ms;
            const int j0 = (int)std::ceil((slope * Lx) / dx);
            em = {0, 0, j0, j0 + std::max(1, (int)std::ceil(depth / dx)) - 1, 0, P.nz - 1, {inflowSpeed, 0, 0}};
        }
        { // cell-quantised emitter: rescale so the delivered discharge matches the requested one
            const double area = (em.j1 - em.j0 + 1) * (em.k1 - em.k0 + 1) * dx * dx;
            double q = (mode == "fall") ? flow : inflowSpeed * width * inflowDepth; em.vel.x = q / area; inflowSpeed = em.vel.x; }
        std::printf("%s: grid %dx%dx%d @ %.2f m | inflow depth %.2f m, speed %.2f m/s, Q %.2f m3/s\n", mode.c_str(), P.nx, P.ny, P.nz, dx, inflowDepth, inflowSpeed, em.dischargeM3s(dx));
        Apic sim(P, terrain); sim.addEmitter(em);
        fs::create_directories(out);
        ParticleCacheWriter cache(out + "/water.tglp");
        const int frames = std::max(1, (int)std::floor(seconds * fps) + 1);
        SurfaceParams sp; sp.cell = surfCell > 0 ? surfCell : dx / 2;
        std::unique_ptr<MddWriter> colMdd; int meshFrames = 0;
        auto emitSurfaces = [&](int f) {
            if (meshEvery > 0 && f % meshEvery == 0) {
                fs::create_directories(out + "/mesh");
                TriMesh tm = reconstructSurface(sim.particles(), P, sp);
                char nm[64]; std::snprintf(nm, sizeof nm, "/mesh/frame_%04d.obj", f);
                std::ofstream o(out + nm); o.imbue(std::locale::classic());
                for (auto& v : tm.v) o << "v " << v.x << ' ' << v.y << ' ' << v.z << '\n';
                for (size_t t = 0; t + 2 < tm.tri.size(); t += 3) o << "f " << tm.tri[t] + 1 << ' ' << tm.tri[t+1] + 1 << ' ' << tm.tri[t+2] + 1 << '\n';
                ++meshFrames;
            }
            if (columnMdd) {
                ColumnSurface cs = columnSurface(sim.particles(), P, terrain, sp);
                if (!colMdd) { writeObj(out + "/surface.obj", columnMesh(cs)); colMdd.reset(new MddWriter(out + "/surface.mdd", frames, (int)cs.y.size(), fps)); }
                colMdd->append(columnVertices(cs));
            }
        };
        cache.append(sim); emitSurfaces(0);
        double maxFall = 0;   // max over frames of the 99th-percentile downward speed (single-particle peaks are noise)
        for (int f = 1; f < frames; ++f) { sim.run(1.0 / fps); cache.append(sim); emitSurfaces(f);
            std::vector<float> d; for (const Particle& q : sim.particles()) d.push_back(-q.vy);
            if (!d.empty()) { size_t k = (size_t)(0.99 * (d.size() - 1)); std::nth_element(d.begin(), d.begin() + (long)k, d.end()); maxFall = std::max(maxFall, (double)d[k]); } }
        // Side view (x right, y up), speed-coloured, spray white.
        const int S = 16, W = (int)(P.nx * dx * S), H = (int)(P.ny * dx * S);
        std::vector<unsigned char> img((size_t)W * H * 3, 14);
        auto put = [&](int x, int y, unsigned char r, unsigned char g, unsigned char b) { if (x < 0 || y < 0 || x >= W || y >= H) return; size_t o = ((size_t)(H - 1 - y) * W + x) * 3; img[o] = r; img[o+1] = g; img[o+2] = b; };
        for (int x = 0; x < W; ++x) { double t = terrain(P.origin.x + x / (double)S, 0.5 * width); for (int y = 0; y < (int)(t * S) && y < H; ++y) put(x, y, 70, 60, 50); }
        auto flags = sim.sprayFlags(); size_t idx = 0;
        for (const Particle& q : sim.particles()) { double sp = std::sqrt(q.vx*q.vx + q.vy*q.vy + q.vz*q.vz), t = std::min(1.0, sp / 8.0); bool spray = flags[idx++];
            for (int d = 0; d < 2; ++d) for (int e = 0; e < 2; ++e) put((int)(q.x * S) + d, (int)(q.y * S) + e, spray ? 255 : (unsigned char)(40 + 215 * t), spray ? 255 : (unsigned char)(120 + 135 * t), 255); }
        { std::ofstream f(out + "/sideview.ppm", std::ios::binary); f << "P6\n" << W << ' ' << H << "\n255\n"; f.write((const char*)img.data(), (std::streamsize)img.size()); }
        const double ideal = std::sqrt(2 * kGravity * height);
        char b[400]; std::snprintf(b, sizeof b,
            "%.1f s in %ld steps | particles %zu | emitted %.2f m3, left %.2f m3, held %.2f m3 | p99 fall speed %.1f m/s%s\n",
            sim.time(), sim.steps(), sim.particles().size(), sim.emittedVolume(), sim.removedVolume(), sim.volume(), maxFall,
            mode == "fall" ? (" (free-fall estimate " + std::to_string(ideal).substr(0, 4) + " m/s)").c_str() : "");
        std::fputs(b, stdout); std::ofstream(out + "/summary.txt") << b;
        if (meshFrames) std::printf("wrote %d surface meshes to %s/mesh (topology varies per frame: OBJ sequence, not MDD)\n", meshFrames, out.c_str());
        if (columnMdd) std::puts("wrote surface.obj + surface.mdd (fixed topology column surface)");
    } catch (std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
