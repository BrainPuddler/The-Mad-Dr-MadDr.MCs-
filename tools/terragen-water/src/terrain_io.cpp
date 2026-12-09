#include "tgwater/hydrology.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace tgw {

static uint32_t hashu(uint32_t x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }
static double lat(int x, int y, unsigned s) { return hashu((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ s * 83492791u) / 4294967295.0; }
static double vnoise(double x, double y, unsigned s) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y); double fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    double a = lat(xi, yi, s), b = lat(xi + 1, yi, s), c = lat(xi, yi + 1, s), d = lat(xi + 1, yi + 1, s);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

Heightfield syntheticTerrain(int n, unsigned seed, double cell_m) {
    Heightfield hf; hf.w = hf.h = n; hf.cell_m = cell_m; hf.z.resize((size_t)n * n);
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        double u = (double)x / n, v = (double)y / n, f = 0, a = 1, fr = 4;
        for (int o = 0; o < 6; ++o) { f += a * vnoise(u * fr, v * fr, seed + o); a *= 0.5; fr *= 2; }
        double tilt = 900.0 * (1.0 - v);                  // high at row 0, drains toward the last row
        double valley = -250.0 * std::exp(-std::pow((u - 0.5) / 0.18, 2));
        hf.z[(size_t)y * n + x] = tilt + 500.0 * f + valley;
    }
    return hf;
}

Heightfield readR32(const std::string& path, int size, double cell_m) {
    std::ifstream f(path, std::ios::binary); if (!f) throw std::runtime_error("cannot open " + path);
    Heightfield hf; hf.w = hf.h = size; hf.cell_m = cell_m; hf.z.resize((size_t)size * size);
    std::vector<float> buf((size_t)size * size);
    f.read((char*)buf.data(), (std::streamsize)(buf.size() * 4));
    if ((size_t)f.gcount() != buf.size() * 4) throw std::runtime_error("r32 file smaller than size*size*4");
    for (size_t i = 0; i < buf.size(); ++i) hf.z[i] = buf[i];
    return hf;
}

// Terragen .ter: "TERRAGEN" "TERRAIN " then 4-char chunks. SIZE/XPTS/YPTS = uint16 (+2 pad),
// SCAL = 3 floats (metres/point), CRAD/CRVM = 4 bytes, ALTW = int16 HeightScale, int16 BaseHeight, int16 data.
// elevation = BaseHeight + HeightScale * v / 65536.
Heightfield readTer(const std::string& path) {
    std::ifstream f(path, std::ios::binary); if (!f) throw std::runtime_error("cannot open " + path);
    std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), {});
    if (b.size() < 16 || std::memcmp(b.data(), "TERRAGENTERRAIN ", 16) != 0) throw std::runtime_error("not a .ter file");
    auto u16 = [&](size_t o) { return (unsigned)(b[o] | b[o + 1] << 8); };
    auto s16 = [&](size_t o) { return (int)(int16_t)(b[o] | b[o + 1] << 8); };
    auto f32 = [&](size_t o) { float v; std::memcpy(&v, &b[o], 4); return v; };
    size_t p = 16; int xp = 0, yp = 0, size = 0; double sc = 30; int hs = 0, bh = 0; size_t dataAt = 0;
    while (p + 8 <= b.size()) {
        std::string tag((char*)&b[p], 4); p += 4;
        if (tag == "SIZE") { size = (int)u16(p) + 1; p += 4; }
        else if (tag == "XPTS") { xp = (int)u16(p); p += 4; }
        else if (tag == "YPTS") { yp = (int)u16(p); p += 4; }
        else if (tag == "SCAL") { if (p + 12 > b.size()) break; sc = f32(p); p += 12; }
        else if (tag == "CRAD" || tag == "CRVM") p += 4;
        else if (tag == "ALTW") { hs = s16(p); bh = s16(p + 2); dataAt = p + 4; break; }
        else throw std::runtime_error("unknown .ter chunk " + tag);
    }
    if (!xp) xp = size;
    if (!yp) yp = size;
    if (!dataAt || xp < 3 || yp < 3 || dataAt + (size_t)xp * yp * 2 > b.size()) throw std::runtime_error("malformed .ter");
    Heightfield hf; hf.w = xp; hf.h = yp; hf.cell_m = sc; hf.z.resize((size_t)xp * yp);
    for (size_t i = 0; i < hf.z.size(); ++i) hf.z[i] = bh + hs * (double)s16(dataAt + i * 2) / 65536.0;
    return hf;
}

void writeTer(const std::string& path, const Heightfield& hf) {
    double lo = *std::min_element(hf.z.begin(), hf.z.end()), hi = *std::max_element(hf.z.begin(), hf.z.end());
    int bh = (int)std::floor((lo + hi) / 2), hs = (int)std::ceil(std::max(hi - bh, bh - lo) * 2 * (65536.0 / 65535.0)) + 1;
    hs = std::min(hs, 32767);
    std::vector<unsigned char> o; auto put = [&](const void* d, size_t n) { o.insert(o.end(), (const unsigned char*)d, (const unsigned char*)d + n); };
    auto w16 = [&](unsigned v) { unsigned char c[2] = {(unsigned char)v, (unsigned char)(v >> 8)}; put(c, 2); };
    put("TERRAGENTERRAIN ", 16);
    put("SIZE", 4); w16((unsigned)std::min(hf.w, hf.h) - 1); w16(0);
    put("XPTS", 4); w16((unsigned)hf.w); w16(0);
    put("YPTS", 4); w16((unsigned)hf.h); w16(0);
    float s[3] = {(float)hf.cell_m, (float)hf.cell_m, (float)hf.cell_m}; put("SCAL", 4); put(s, 12);
    float cr = 6370000.f; put("CRAD", 4); put(&cr, 4); unsigned cv = 0; put("CRVM", 4); put(&cv, 4);
    put("ALTW", 4); w16((unsigned)(hs & 0xffff)); w16((unsigned)(bh & 0xffff));
    for (double z : hf.z) { long v = std::lround((z - bh) * 65536.0 / hs); v = std::max(-32768L, std::min(32767L, v)); w16((unsigned)(v & 0xffff)); }
    std::ofstream f(path, std::ios::binary); f.write((const char*)o.data(), (std::streamsize)o.size());
    if (!f) throw std::runtime_error("cannot write " + path);
}

}  // namespace tgw
