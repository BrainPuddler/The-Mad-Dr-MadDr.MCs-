#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include "tgwater/recipe.hpp"
#include "tgwater/rpc.hpp"
#include "tgwater/tgc.hpp"

using namespace tgw;

static void usage() {
    std::puts(
"tgwater - water setups for Terragen 4.8 (fast streams and waterfalls first)\n\n"
"usage: tgwater <stream|waterfall|river|lake> [key=value ...] [options]\n\n"
"stream/river keys: width depth slope n          (m, m, m/m, Manning n)\n"
"waterfall keys:    height width flow            (m, m, m3/s)\n"
"lake keys:         wind fetch                   (m/s, m)\n"
"all:               seed\n\n"
"options:\n"
"  --out FILE.tgc   write a Terragen clip (File > Insert Clip File)\n"
"  --rpc            build the nodes in the running Terragen via RPC\n"
"  --validate       with --rpc: skip + report params Terragen does not know\n"
"  --host H --port P  RPC endpoint (default 127.0.0.1:36971)\n"
"  --quiet          no derived-numbers report");
}

int main(int argc, char** argv) {
    if (argc < 2 || !std::strcmp(argv[1], "-h") || !std::strcmp(argv[1], "--help")) { usage(); return argc < 2 ? 2 : 0; }
    const std::string preset = argv[1];
    Options op; std::string out; bool rpc = false, validate = false, quiet = false;
    RpcClient client;
    std::map<std::string, double*> keys = {
        {"width", nullptr}, {"depth", &op.stream.depth_m}, {"slope", &op.stream.slope},
        {"n", &op.stream.manning_n}, {"height", &op.fall.height_m}, {"flow", &op.fall.discharge_m3s},
        {"wind", &op.lake.wind_ms}, {"fetch", &op.lake.fetch_m}};

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto need = [&](const char* what) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", what); std::exit(2); }
            return argv[++i];
        };
        if (a == "--out") out = need("--out");
        else if (a == "--rpc") rpc = true;
        else if (a == "--validate") validate = true;
        else if (a == "--quiet") quiet = true;
        else if (a == "--host") client.host = need("--host");
        else if (a == "--port") client.port = std::atoi(need("--port"));
        else if (a.find('=') != std::string::npos) {
            std::string k = a.substr(0, a.find('=')); const char* vs = a.c_str() + a.find('=') + 1;
            char* end = nullptr; double v = std::strtod(vs, &end);
            if (end == vs || *end) { std::fprintf(stderr, "bad number in '%s'\n", a.c_str()); return 2; }
            if (k == "seed") op.seed = (unsigned)v;
            else if (k == "width") { op.stream.width_m = v; op.fall.width_m = v; }
            else if (keys.count(k) && keys[k]) {
                if (v <= 0) { std::fprintf(stderr, "%s must be > 0\n", k.c_str()); return 2; }
                *keys[k] = v;
            } else { std::fprintf(stderr, "unknown key '%s'\n", k.c_str()); return 2; }
            if (k == "width" && v <= 0) { std::fprintf(stderr, "width must be > 0\n"); return 2; }
        } else { std::fprintf(stderr, "unknown argument '%s'\n", a.c_str()); usage(); return 2; }
    }

    Recipe rc;
    if (preset == "stream") rc = buildStream(op);
    else if (preset == "waterfall") rc = buildWaterfall(op);
    else if (preset == "river") rc = buildRiver(op);
    else if (preset == "lake") rc = buildLake(op);
    else { std::fprintf(stderr, "unknown preset '%s'\n", preset.c_str()); usage(); return 2; }

    if (!quiet) { std::printf("%s\n", rc.name.c_str()); for (auto& l : rc.report) std::printf("  %s\n", l.c_str()); }
    if (out.empty() && !rpc) out = preset + ".tgc";
    if (!out.empty()) {
        std::ofstream f(out, std::ios::binary);
        f << toTgc(rc);
        if (!f) { std::fprintf(stderr, "cannot write %s\n", out.c_str()); return 1; }
        std::printf("wrote %s (%zu nodes)\n", out.c_str(), rc.nodes.size());
    }
    if (rpc) {
        try {
            ApplyReport r = applyRecipe(client, rc, validate);
            std::printf("rpc: %d nodes created, %d params set, %d links set\n", r.created, r.paramsSet, r.linksSet);
            for (auto& s : r.failedNodes) std::printf("  could not create: %s\n", s.c_str());
            for (auto& s : r.unknownParams) std::printf("  unknown param (skipped): %s\n", s.c_str());
            if (!r.failedNodes.empty() || !r.unknownParams.empty()) return 3;
        } catch (std::exception& e) { std::fprintf(stderr, "error: %s\n", e.what()); return 1; }
    }
    return 0;
}
