#include "tgwater/hydrology.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace tgw {

Mesh riverRibbons(const HydroResult& R) {
    Mesh m;
    for (const RiverSegment& s : R.rivers) {
        const size_t n = s.pts.size(); if (n < 2) continue;
        int base = (int)m.v.size(); double along = 0;
        for (size_t i = 0; i < n; ++i) {
            size_t a = i ? i - 1 : 0, c = i + 1 < n ? i + 1 : i;
            double tx = s.pts[c].x - s.pts[a].x, tz = s.pts[c].z - s.pts[a].z, l = std::hypot(tx, tz);
            if (l < 1e-9) { tx = 1; tz = 0; l = 1; }
            double nx = -tz / l * s.width_m * 0.5, nz = tx / l * s.width_m * 0.5;
            if (i) along += std::hypot(s.pts[i].x - s.pts[i-1].x, s.pts[i].z - s.pts[i-1].z);
            m.v.push_back({s.pts[i].x + nx, s.pts[i].y, s.pts[i].z + nz}); m.flowParam.push_back(along);
            m.v.push_back({s.pts[i].x - nx, s.pts[i].y, s.pts[i].z - nz}); m.flowParam.push_back(along);
        }
        for (size_t i = 0; i + 1 < n; ++i) {
            int a = base + (int)i * 2;
            for (int k : {a, a + 1, a + 2, a + 1, a + 3, a + 2}) m.tri.push_back(k);
        }
    }
    return m;
}

void writeObj(const std::string& path, const Mesh& m) {
    std::ofstream f(path); if (!f) throw std::runtime_error("cannot write " + path);
    f.imbue(std::locale::classic());
    for (auto& v : m.v) f << "v " << v.x << ' ' << v.y << ' ' << v.z << '\n';
    for (size_t i = 0; i + 2 < m.tri.size(); i += 3) f << "f " << m.tri[i] + 1 << ' ' << m.tri[i+1] + 1 << ' ' << m.tri[i+2] + 1 << '\n';
}

static void be32(std::ofstream& f, const void* p) {
    unsigned char b[4]; std::memcpy(b, p, 4);
    unsigned char o[4] = {b[3], b[2], b[1], b[0]};   // host is little-endian on every supported target
    f.write((const char*)o, 4);
}

void writeMddWave(const std::string& path, const Mesh& m, int frames, double fps, double amp, double speed, double wl) {
    if (frames < 1 || fps <= 0 || wl <= 0) throw std::runtime_error("bad mdd parameters");
    std::ofstream f(path, std::ios::binary); if (!f) throw std::runtime_error("cannot write " + path);
    int32_t nf = frames, np = (int32_t)m.v.size(); be32(f, &nf); be32(f, &np);
    for (int i = 0; i < frames; ++i) { float t = (float)(i / fps); be32(f, &t); }
    const double k = 2 * 3.14159265358979323846 / wl;
    for (int i = 0; i < frames; ++i) {
        double t = i / fps;
        for (size_t p = 0; p < m.v.size(); ++p) {
            float c[3] = {(float)m.v[p].x, (float)(m.v[p].y + amp * std::sin(k * (m.flowParam[p] - speed * t))), (float)m.v[p].z};
            for (float v : c) be32(f, &v);
        }
    }
}

MddWriter::MddWriter(const std::string& path, int frames, int points, double fps) : f_(std::fopen(path.c_str(), "wb")), frames_(frames), points_(points) {
    if (!f_) throw std::runtime_error("cannot write " + path);
    if (frames < 1 || points < 1 || fps <= 0) { std::fclose(f_); throw std::runtime_error("bad mdd parameters"); }
    auto w = [&](const void* p) { unsigned char b[4]; std::memcpy(b, p, 4); unsigned char o[4] = {b[3], b[2], b[1], b[0]}; std::fwrite(o, 1, 4, f_); };
    int32_t a = frames, b = points; w(&a); w(&b);
    for (int i = 0; i < frames; ++i) { float t = (float)(i / fps); w(&t); }
}
void MddWriter::append(const std::vector<Vec3>& pts) {
    if ((int)pts.size() != points_ || n_ >= frames_) throw std::runtime_error("mdd frame mismatch");
    for (const Vec3& p : pts) for (double d : {p.x, p.y, p.z}) {
        float v = (float)d; unsigned char b[4]; std::memcpy(b, &v, 4); unsigned char o[4] = {b[3], b[2], b[1], b[0]}; std::fwrite(o, 1, 4, f_);
    }
    ++n_;
}
MddWriter::~MddWriter() { if (f_) std::fclose(f_); }

}  // namespace tgw
