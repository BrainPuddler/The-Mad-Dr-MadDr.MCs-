#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include "tgwater/hydrology.hpp"
#include "tgwater/swe.hpp"

using namespace tgw;
namespace fs = std::filesystem;

static void usage() {
    std::puts(
"tgwater-swe: shallow-water simulation of lakes and wide rivers on a heightfield\n\n"
"input: --ter F.ter | --r32 F --size N --cell M | --synthetic N [--seed S]\n"
"  --out DIR          (default swe_out)\n"
"  --seconds T        simulated time (default 600)\n"
"  --fps F            output frame rate in sim-time (default 1 frame per 10 s => 0.1)\n"
"  --runoff Q         m3/s per km2 for river sources (default 3; hydrology default is 0.03,\n"
"                     raised here so a coarse grid carries resolvable rivers)\n"
"  --river-cells C    upstream cells to count as river (default 150)\n"
"  --manning N        bed roughness (default 0.035)\n"
"  --no-lakes         start dry instead of pre-filling hydrology lakes\n"
"  --crop X Y W H     sub-window exported as OBJ/MDD surface (default: whole grid, max 160x160)\n"
"writes: depth.pgm speed.pgm foam.pgm water.tgsw surface.obj surface.mdd summary.txt");
}

static void pgm(const std::string& path, int w, int h, const std::vector<double>& v, double maxv) {
    std::ofstream f(path, std::ios::binary); f << "P5\n" << w << ' ' << h << "\n255\n";
    for (double d : v) f.put((char)(unsigned char)(255.0 * std::min(1.0, std::max(0.0, d / (maxv > 0 ? maxv : 1)))));
}

int main(int argc, char** argv) {
    std::string ter, r32, out = "swe_out"; int size = 0, syn = 0; unsigned seed = 1; double cell = 30, seconds = 600, fps = 0.1, runoff = 3;
    HydroParams hp; hp.riverMinCells = 150; SweParams sp; bool lakes = true; int crop[4] = {-1, 0, 0, 0};
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() -> const char* { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); } return argv[++i]; };
        if (a == "--ter") ter = val(); else if (a == "--r32") r32 = val(); else if (a == "--size") size = std::atoi(val());
        else if (a == "--cell") cell = std::atof(val()); else if (a == "--synthetic") syn = std::atoi(val());
        else if (a == "--seed") seed = (unsigned)std::atoi(val()); else if (a == "--out") out = val();
        else if (a == "--seconds") seconds = std::atof(val()); else if (a == "--fps") fps = std::atof(val());
        else if (a == "--runoff") runoff = std::atof(val()); else if (a == "--river-cells") hp.riverMinCells = std::atof(val());
        else if (a == "--manning") sp.manning_n = std::atof(val()); else if (a == "--no-lakes") lakes = false;
        else if (a == "--crop") for (int k = 0; k < 4; ++k) crop[k] = std::atoi(val());
        else { usage(); return a == "-h" || a == "--help" ? 0 : 2; }
    }
    try {
        Heightfield hf;
        if (!ter.empty()) hf = readTer(ter);
        else if (!r32.empty()) { if (size < 3) { std::fprintf(stderr, "--r32 needs --size\n"); return 2; } hf = readR32(r32, size, cell); }
        else if (syn >= 16) hf = syntheticTerrain(syn, seed, cell);
        else { usage(); return 2; }
        if (seconds <= 0 || fps <= 0) { std::fprintf(stderr, "--seconds and --fps must be > 0\n"); return 2; }
        hp.specificDischarge = runoff;
        HydroResult R = analyze(hf, hp);
        Swe sim(hf, sp);
        if (lakes) { std::vector<double> lvl(hf.z.size(), -1e30); for (size_t i = 0; i < lvl.size(); ++i) if (R.grid.lakeId[i] >= 0) lvl[i] = R.grid.filled[i]; sim.fillToLevel(lvl); }
        sim.setSources(sourcesFromRivers(R, hf.cell_m));
        fs::create_directories(out);

        int cx = crop[0], cy = crop[1], cw = crop[2], ch = crop[3];
        if (cx < 0) { cx = 0; cy = 0; cw = std::min(hf.w, 160); ch = std::min(hf.h, 160); }
        if (cx + cw > hf.w || cy + ch > hf.h || cw < 2 || ch < 2) { std::fprintf(stderr, "bad --crop\n"); return 2; }
        const int frames = std::max(1, (int)std::floor(seconds * fps) + 1);
        SweCacheWriter cache(out + "/water.tgsw", hf.w, hf.h, hf.cell_m);
        MddWriter mdd(out + "/surface.mdd", frames, cw * ch, 24);
        auto surface = [&]() { std::vector<Vec3> p; p.reserve((size_t)cw * ch);
            for (int y = cy; y < cy + ch; ++y) for (int x = cx; x < cx + cw; ++x) {
                size_t i = (size_t)y * hf.w + x; p.push_back({x * hf.cell_m, sim.bed()[i] + sim.depth()[i], y * hf.cell_m}); }
            return p; };
        Mesh grid; { auto p = surface(); grid.v = p; grid.flowParam.assign(p.size(), 0);
            for (int y = 0; y + 1 < ch; ++y) for (int x = 0; x + 1 < cw; ++x) { int a = y * cw + x;
                for (int k : {a, a + cw, a + 1, a + 1, a + cw, a + cw + 1}) grid.tri.push_back(k); } }
        writeObj(out + "/surface.obj", grid);
        const double v0 = sim.totalVolume();
        cache.append(sim); mdd.append(surface());
        for (int f = 1; f < frames; ++f) { sim.run(1.0 / fps); cache.append(sim); mdd.append(surface()); }
        double maxd = 0; for (double d : sim.depth()) maxd = std::max(maxd, d);
        pgm(out + "/depth.pgm", hf.w, hf.h, sim.depth(), std::max(maxd, 1.0));
        std::vector<double> sp2(hf.z.size()), u = sim.velocityU(), v = sim.velocityV();
        for (size_t i = 0; i < sp2.size(); ++i) sp2[i] = std::hypot(u[i], v[i]);
        pgm(out + "/speed.pgm", hf.w, hf.h, sp2, 8.0);
        pgm(out + "/foam.pgm", hf.w, hf.h, foamMask(sim), 1.0);
        char b[400]; std::snprintf(b, sizeof b,
            "%dx%d @ %.1f m | %.0f s simulated in %ld steps | %zu sources | %d frames\n"
            "volume %.0f -> %.0f m3 | in %.0f | out %.0f | balance error %.3g m3 | max speed %.2f m/s | max depth %.2f m\n",
            hf.w, hf.h, hf.cell_m, sim.time(), sim.steps(), sourcesFromRivers(R, hf.cell_m).size(), frames,
            v0, sim.totalVolume(), sim.inflowVolume(), sim.outflowVolume(),
            sim.totalVolume() - v0 - sim.inflowVolume() + sim.outflowVolume(), sim.maxSpeed(), maxd);
        std::fputs(b, stdout); std::ofstream(out + "/summary.txt") << b;
    } catch (std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
