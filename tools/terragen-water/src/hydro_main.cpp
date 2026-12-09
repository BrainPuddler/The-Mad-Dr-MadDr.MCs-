#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include "tgwater/hydro.hpp"
#include "tgwater/hydrology.hpp"

using namespace tgw;
namespace fs = std::filesystem;

static void usage() {
    std::puts(
"tgwater-hydro: watersheds, rivers, lakes and waterfalls from a heightfield\n\n"
"input (one of):\n"
"  --ter FILE.ter            Terragen terrain export (File > Export heightfield)\n"
"  --r32 FILE --size N --cell M   raw little-endian float32, N x N, M metres/cell\n"
"  --synthetic N [--seed S]  built-in test terrain, N x N cells\n"
"options:\n"
"  --out DIR                 output folder (default hydro_out)\n"
"  --river-cells C           upstream cells to count as river (default 200)\n"
"  --runoff Q                m3/s per km2 (default 0.03)\n"
"  --lake-depth D            min lake depth in m (default 0.25)\n"
"  --mdd-frames F            frames in the MDD wave test (default 48, 0 = skip)\n"
"writes: rivers.csv lakes.csv waterfalls.csv accumulation.pgm rivers.obj rivers.mdd summary.txt");
}

int main(int argc, char** argv) {
    std::string ter, r32, out = "hydro_out"; int size = 0, syn = 0, frames = 48; unsigned seed = 1; double cell = 30;
    HydroParams P;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto val = [&]() -> const char* { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); } return argv[++i]; };
        if (a == "--ter") ter = val(); else if (a == "--r32") r32 = val(); else if (a == "--size") size = std::atoi(val());
        else if (a == "--cell") cell = std::atof(val()); else if (a == "--synthetic") syn = std::atoi(val());
        else if (a == "--seed") seed = (unsigned)std::atoi(val()); else if (a == "--out") out = val();
        else if (a == "--river-cells") P.riverMinCells = std::atof(val()); else if (a == "--runoff") P.specificDischarge = std::atof(val());
        else if (a == "--lake-depth") P.lakeMinDepth_m = std::atof(val()); else if (a == "--mdd-frames") frames = std::atoi(val());
        else { usage(); return a == "-h" || a == "--help" ? 0 : 2; }
    }
    try {
        Heightfield hf;
        if (!ter.empty()) hf = readTer(ter);
        else if (!r32.empty()) { if (size < 3) { std::fprintf(stderr, "--r32 needs --size\n"); return 2; } hf = readR32(r32, size, cell); }
        else if (syn >= 16) hf = syntheticTerrain(syn, seed, cell);
        else { usage(); return 2; }
        HydroResult R = analyze(hf, P);
        fs::create_directories(out);
        std::ofstream rv(out + "/rivers.csv"); rv.imbue(std::locale::classic());
        rv << "segment,downstream,length_m,discharge_m3s,width_m,depth_m,slope,velocity_ms,froude,x0,z0,y0\n";
        for (auto& s : R.rivers) {
            StreamSpec ss; ss.width_m = s.width_m; ss.depth_m = s.depth_m; ss.slope = std::max(s.slope, 1e-4); ss.manning_n = s.slope > 0.05 ? 0.06 : 0.04;
            StreamLook L = analyzeStream(ss);
            rv << s.id << ',' << s.downstream << ',' << s.length_m << ',' << s.discharge_m3s << ',' << s.width_m << ',' << s.depth_m << ','
               << s.slope << ',' << L.velocity_ms << ',' << L.froude << ',' << s.pts[0].x << ',' << s.pts[0].z << ',' << s.pts[0].y << '\n';
        }
        std::ofstream lk(out + "/lakes.csv"); lk.imbue(std::locale::classic());
        lk << "id,level_m,area_m2,volume_m3,max_depth_m,cells\n";
        for (auto& l : R.lakes) lk << l.id << ',' << l.level_m << ',' << l.area_m2 << ',' << l.volume_m3 << ',' << l.maxDepth_m << ',' << l.cells << '\n';
        std::ofstream wf(out + "/waterfalls.csv"); wf.imbue(std::locale::classic());
        wf << "segment,x,z,top_y,height_m,width_m,discharge_m3s,tgwater_command\n";
        for (auto& f : R.falls)
            wf << f.segment << ',' << f.top.x << ',' << f.top.z << ',' << f.top.y << ',' << f.height_m << ',' << f.width_m << ',' << f.discharge_m3s
               << ",\"tgwater waterfall height=" << f.height_m << " width=" << f.width_m << " flow=" << f.discharge_m3s << "\"\n";
        { // accumulation, log-scaled
            std::ofstream pg(out + "/accumulation.pgm", std::ios::binary); pg << "P5\n" << R.grid.w << ' ' << R.grid.h << "\n255\n";
            double mx = 0; for (double a : R.grid.acc) mx = std::max(mx, a); double lm = std::log(mx + 1);
            for (double a : R.grid.acc) pg.put((char)(unsigned char)(255.0 * std::log(a + 1) / (lm > 0 ? lm : 1)));
        }
        Mesh m = riverRibbons(R); writeObj(out + "/rivers.obj", m);
        if (frames > 0 && !m.v.empty()) writeMddWave(out + "/rivers.mdd", m, frames, 24, 0.15, 3.0, 4.0);
        char buf[256]; std::ofstream sm(out + "/summary.txt");
        std::snprintf(buf, sizeof buf, "grid %dx%d @ %.1f m | %zu river segments | %zu lakes | %zu waterfalls | mesh %zu verts\n",
                      hf.w, hf.h, hf.cell_m, R.rivers.size(), R.lakes.size(), R.falls.size(), m.v.size());
        std::fputs(buf, stdout); sm << buf;
    } catch (std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
    return 0;
}
