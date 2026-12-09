#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdio>
#include <fstream>
#include "tgwater/hydro.hpp"
#include "tgwater/hydrology.hpp"
#include "tgwater/swe.hpp"
#include "tgwater/apic.hpp"
#include "tgwater/surface.hpp"
#include "tgwater/json.hpp"
#include "tgwater/recipe.hpp"
#include "tgwater/tgc.hpp"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

int main() {
    using namespace tgw;
    // Manning, hand-computed: R=1/3, V=R^(2/3)*sqrt(.08)/.06 = 2.266 m/s, Fr=1.144
    StreamLook s = analyzeStream({});
    CHECK(near(s.velocity_ms, 2.266, 0.005));
    CHECK(near(s.froude, 1.144, 0.005));
    CHECK(near(s.discharge_m3s, 2.266 * 1.6, 0.01));
    CHECK(near(s.standing_wave_m, 2 * 3.14159265 * 2.266 * 2.266 / 9.80665, 0.01));
    CHECK(s.foam_amount > 0 && s.foam_amount <= 1);
    // Steeper => faster, more foam; never NaN on junk input.
    StreamSpec steep; steep.slope = 0.2;
    CHECK(analyzeStream(steep).velocity_ms > s.velocity_ms);
    StreamSpec junk{-1, -1, -1, -1};
    CHECK(std::isfinite(analyzeStream(junk).velocity_ms));

    // Free fall 30 m: v=sqrt(2*9.80665*30)=24.26, t=2.473
    FallLook f = analyzeFall({});
    CHECK(near(f.impact_speed_ms, 24.26, 0.01));
    CHECK(near(f.fall_time_s, 2.473, 0.01));
    CHECK(near(f.sheet_thickness_m, 4.0 / (6.0 * 24.26), 1e-4));
    CHECK(f.whiteness >= 0 && f.whiteness <= 1);
    FallSpec tall; tall.height_m = 120;
    CHECK(analyzeFall(tall).whiteness > f.whiteness);

    LakeLook l = analyzeLake({});
    CHECK(l.sig_wave_height_m > 0 && l.wavelength_m > 0);
    CHECK(analyzeLake({12, 2000}).sig_wave_height_m > l.sig_wave_height_m);

    // JSON
    Json j = parseJson("{\"a\":[1,\"x\\u00e9\",true,null],\"b\":{\"c\":-2.5e1}}");
    CHECK(j.find("a") && j.find("a")->a.size() == 4);
    CHECK(j.find("a")->a[1].s == "x\xc3\xa9");
    CHECK(near(j.find("b")->find("c")->n, -25, 1e-9));
    bool threw = false; try { parseJson("{\"a\":"); } catch (std::exception&) { threw = true; }
    CHECK(threw);
    threw = false; try { parseJson("[1] x"); } catch (std::exception&) { threw = true; }
    CHECK(threw);
    CHECK(jsonQuote("a\"b\n") == "\"a\\\"b\\n\"");

    // Recipes: every link target exists, names unique, XML escaped.
    Options op;
    for (Recipe r : {buildStream(op), buildWaterfall(op), buildRiver(op), buildLake(op)}) {
        for (auto& n : r.nodes) {
            for (auto& lk : n.links) {
                bool found = false;
                for (auto& m : r.nodes) if (m.name == lk.second) found = true;
                CHECK(found);
            }
            int dup = 0; for (auto& m : r.nodes) if (m.name == n.name) ++dup;
            CHECK(dup == 1);
        }
        std::string x = toTgc(r);
        CHECK(x.find("<terragen_clip>") != std::string::npos);
        CHECK(x.find("nan") == std::string::npos && x.find("inf") == std::string::npos);
    }
    CHECK(xmlEscape("a<b&\"c") == "a&lt;b&amp;&quot;c");


    // ---- hydrology ----
    {
        // Tilted plane with a bowl: water must pool in the bowl and still drain to the edge.
        Heightfield hf; hf.w = hf.h = 40; hf.cell_m = 10; hf.z.resize(1600);
        for (int y = 0; y < 40; ++y) for (int x = 0; x < 40; ++x) {
            double z = 100.0 - 1.0 * y;
            double dx = x - 20, dy = y - 15; if (dx*dx + dy*dy < 16) z -= 8.0;   // pit, ~4 cells radius
            hf.z[(size_t)y * 40 + x] = z;
        }
        HydroParams hp; hp.riverMinCells = 30;
        HydroResult r = analyze(hf, hp);
        CHECK(r.lakes.size() == 1);
        if (!r.lakes.empty()) {
            CHECK(r.lakes[0].maxDepth_m > 4 && r.lakes[0].volume_m3 > 0);
            double mn = 1e9; for (size_t i = 0; i < r.grid.lakeId.size(); ++i) if (r.grid.lakeId[i] == 0) mn = std::min(mn, hf.z[i]);
            CHECK(near(r.lakes[0].level_m - r.lakes[0].maxDepth_m, mn, 0.01));
        }
        // Mass conservation: cells draining out of the grid account for every cell.
        double total = 0; for (size_t i = 0; i < r.grid.acc.size(); ++i) if (r.grid.dir[i] < 0) total += r.grid.acc[i];
        CHECK(near(total, 1600, 1e-9));
        // Accumulation never decreases downstream.
        bool mono = true;
        for (int y = 1; y < 39; ++y) for (int x = 1; x < 39; ++x) {
            size_t i = (size_t)y * 40 + x; int d = r.grid.dir[i];
            static const int DXx[8] = {1,1,0,-1,-1,-1,0,1}, DYy[8] = {0,1,1,1,0,-1,-1,-1};
            size_t j = (size_t)(y + DYy[d]) * 40 + x + DXx[d];
            if (r.grid.acc[j] < r.grid.acc[i] + 1 - 1e-9) mono = false;
        }
        CHECK(mono);
        CHECK(!r.rivers.empty());
        for (auto& s : r.rivers) CHECK(s.discharge_m3s > 0 && s.pts.size() >= 2);

        // A cliff produces a waterfall of roughly the right height.
        Heightfield c = hf; for (int y = 0; y < 40; ++y) for (int x = 0; x < 40; ++x) c.z[(size_t)y*40+x] = 100.0 - 0.2*y - (y > 20 ? 20.0 : 0.0);
        HydroParams hc; hc.riverMinCells = 5; HydroResult rc = analyze(c, hc);
        bool found = false; for (auto& f : rc.falls) if (f.height_m > 15 && f.height_m < 25) found = true;
        CHECK(found);

        // .ter round trip (int16 quantisation: ~ range/65536 error).
        writeTer("/tmp/tgw_rt.ter", hf);
        Heightfield b = readTer("/tmp/tgw_rt.ter");
        CHECK(b.w == 40 && b.h == 40 && near(b.cell_m, 10, 1e-6));
        double maxe = 0; for (size_t i = 0; i < hf.z.size(); ++i) maxe = std::max(maxe, std::fabs(hf.z[i] - b.z[i]));
        CHECK(maxe < 0.1);
        std::remove("/tmp/tgw_rt.ter");

        // MDD: header + size exactly as the Lightwave format defines.
        Mesh m = riverRibbons(r); CHECK(!m.v.empty());
        writeMddWave("/tmp/tgw_t.mdd", m, 5, 24, 0.1, 2, 4);
        std::ifstream f("/tmp/tgw_t.mdd", std::ios::binary | std::ios::ate);
        CHECK((size_t)f.tellg() == 8 + 5 * 4 + (size_t)5 * m.v.size() * 12);
        f.seekg(0); unsigned char h[8]; f.read((char*)h, 8);
        CHECK(h[3] == 5 && h[7] == (m.v.size() & 255));
        std::remove("/tmp/tgw_t.mdd");
        // Bad inputs fail loudly.
        threw = false; try { readTer("/nonexistent.ter"); } catch (std::exception&) { threw = true; } CHECK(threw);
        Heightfield tiny; tiny.w = tiny.h = 2; tiny.z.assign(4, 0);
        threw = false; try { analyze(tiny); } catch (std::exception&) { threw = true; } CHECK(threw);
        // Determinism.
        CHECK(syntheticTerrain(32, 7).z == syntheticTerrain(32, 7).z);
    }

    // ---- shallow water ----
    {
        // 1. Well-balanced: a lake at rest over a rough bed must stay at rest (no spurious currents).
        Heightfield bed = syntheticTerrain(48, 3, 20.0);
        double lo = 1e9; for (double z : bed.z) lo = std::min(lo, z);
        std::vector<double> level(bed.z.size(), lo + 150.0);
        SweParams wp; wp.boundary = Boundary::Wall;
        Swe rest(bed, wp); rest.fillToLevel(level);
        double v0 = rest.totalVolume();
        for (int i = 0; i < 300; ++i) rest.step(1e9);
        CHECK(rest.maxSpeed() < 1e-6);
        CHECK(near(rest.totalVolume(), v0, v0 * 1e-12));

        // 2. Dam break on a flat floor with walls: mass conserved, depth non-negative, front bounded by 2*sqrt(g*h0).
        Heightfield flat; flat.w = 64; flat.h = 8; flat.cell_m = 1; flat.z.assign(64 * 8, 0.0);
        Swe dam(flat, wp); std::vector<double> lv(flat.z.size(), 0.0);
        for (int y = 0; y < 8; ++y) for (int x = 0; x < 32; ++x) lv[(size_t)y * 64 + x] = 2.0;
        dam.fillToLevel(lv); double dv = dam.totalVolume();
        dam.run(3.0);
        CHECK(near(dam.totalVolume(), dv, dv * 1e-10));
        double mn = 1e9, front = 0; const auto& dd = dam.depth();
        for (size_t i = 0; i < dd.size(); ++i) { mn = std::min(mn, dd[i]); if (dd[i] > 0.01) front = std::max(front, (double)(i % 64)); }
        CHECK(mn >= 0);
        CHECK(front - 32 <= 2 * std::sqrt(9.80665 * 2.0) * 3.0 + 2);
        CHECK(front > 33);   // water actually moved
        // 1D symmetry: rows identical.
        CHECK(near(dd[3 * 64 + 40], dd[5 * 64 + 40], 1e-9));

        // 3. Steady inflow down a tilted channel with open ends: outflow converges to inflow.
        Heightfield ch; ch.w = 60; ch.h = 12; ch.cell_m = 5; ch.z.resize(60 * 12);
        for (int y = 0; y < 12; ++y) for (int x = 0; x < 60; ++x) ch.z[(size_t)y * 60 + x] = (59 - x) * 0.05;
        SweParams op2; op2.boundary = Boundary::Open; op2.manning_n = 0.03;
        Swe riv(ch, op2); riv.setSources({{2, 6, 5.0}});
        riv.run(1500); double o1 = riv.outflowVolume(), i1 = riv.inflowVolume();
        riv.run(300); double rate = (riv.outflowVolume() - o1) / 300.0, rin = (riv.inflowVolume() - i1) / 300.0;
        CHECK(near(rin, 5.0, 1e-6));
        CHECK(near(rate, 5.0, 0.05));
        CHECK(near(riv.totalVolume(), riv.inflowVolume() - riv.outflowVolume(), 1e-6));

        // 4. Bad parameters fail loudly; sources outside the grid are ignored, not UB.
        SweParams bad; bad.cfl = 2;
        threw = false; try { Swe x(flat, bad); } catch (std::exception&) { threw = true; } CHECK(threw);
        Swe oob(flat, wp); oob.setSources({{-5, 2, 1.0}, {999, 2, 1.0}}); oob.run(1);
        CHECK(oob.totalVolume() == 0);

        // 5. Determinism: identical runs give identical bits.
        Swe a(bed, wp), b2(bed, wp); a.fillToLevel(level); b2.fillToLevel(level);
        a.setSources({{10, 10, 2.0}}); b2.setSources({{10, 10, 2.0}});
        a.run(30); b2.run(30);
        CHECK(a.depth() == b2.depth());
    }

    // ---- APIC local solver ----
    {
        auto flatFloor = [](double, double) { return 0.0; };
        // 1. Free fall: a block of water in open air feels no pressure gradient; v = -g t, y = y0 - g t^2/2.
        LocalParams fp; fp.nx = 12; fp.ny = 40; fp.nz = 12; fp.dx = 0.25;
        Apic fall(fp, flatFloor); fall.fillBox(4, 7, 30, 33, 4, 7);
        auto com = [](const Apic& a) { double y = 0, vy = 0; for (auto& q : a.particles()) { y += q.y; vy += q.vy; } double n = (double)a.particles().size(); return std::make_pair(y / n, vy / n); };
        auto c0 = com(fall); size_t n0 = fall.particles().size();
        fall.run(0.5);
        auto c1 = com(fall);
        CHECK(near(c1.second, -9.80665 * fall.time(), 0.15));
        CHECK(near(c0.first - c1.first, 0.5 * 9.80665 * fall.time() * fall.time(), 0.1));
        CHECK(fall.particles().size() == n0);

        // 2. Hydrostatic rest in a closed basin: volume conserved, surface stays put, speeds die out.
        LocalParams bp; bp.nx = 24; bp.ny = 24; bp.nz = 12; bp.dx = 0.25;
        Apic basin(bp, [](double x, double) { return x > 5.0 ? 100.0 : 0.0; });
        basin.fillBox(0, 19, 0, 7, 0, 11);
        double vol0 = basin.volume(); basin.run(3.0);
        CHECK(near(basin.volume(), vol0, vol0 * 1e-3));
        double top = 0; for (auto& q : basin.particles()) top = std::max(top, (double)q.y);
        CHECK(near(top, 2.0, 0.08));
        CHECK(basin.maxSpeed() < 0.1);
        CHECK(basin.lastPressureResidual() < 1e-5);

        // 3. Emitter delivers exactly the requested discharge, independent of how the grid responds.
        LocalParams ep; ep.nx = 40; ep.ny = 12; ep.nz = 8; ep.dx = 0.25;
        Apic chan(ep, flatFloor); Emitter em{0, 0, 0, 1, 0, 7, {1.0, 0, 0}}; chan.addEmitter(em);
        chan.run(4.0);
        CHECK(near(chan.emittedVolume(), em.dischargeM3s(0.25) * chan.time(), 0.02));
        // particle bookkeeping closes: emitted = held + removed
        CHECK(near(chan.emittedVolume(), chan.volume() + chan.removedVolume(), 1e-9));

        // 4. Waterfall: bounded speed, nothing lost, never stuck.
        LocalParams wp2; wp2.nx = 40; wp2.ny = 36; wp2.nz = 8; wp2.dx = 0.25;
        Apic wf(wp2, [](double x, double) { return x < 3.0 ? 6.0 : 0.0; });
        Emitter we{0, 0, 24, 25, 0, 7, {1.3, 0, 0}}; wf.addEmitter(we);
        wf.run(5.0);
        CHECK(wf.maxSpeed() < 1.6 * std::sqrt(2 * 9.80665 * 7.0));
        CHECK(wf.maxSpeed() > 0.7 * std::sqrt(2 * 9.80665 * 6.0));   // water actually fell the 6 m
        CHECK(wf.lastPressureResidual() < 1e-4);

        // 5. Determinism and input validation.
        auto run1 = [&]() { Apic a(wp2, [](double x, double) { return x < 3.0 ? 6.0 : 0.0; }); a.addEmitter(we); a.run(1.0); return a.particles(); };
        auto pa = run1(), pb = run1();
        bool same = pa.size() == pb.size(); for (size_t i = 0; same && i < pa.size(); ++i) same = pa[i].x == pb[i].x && pa[i].vy == pb[i].vy;
        CHECK(same);
        LocalParams badp; badp.dx = -1; threw = false; try { Apic x(badp, flatFloor); } catch (std::exception&) { threw = true; } CHECK(threw);
    }

    // ---- surface reconstruction ----
    {
        LocalParams sp; sp.nx = 16; sp.ny = 16; sp.nz = 16; sp.dx = 0.25;
        auto flat = [](double, double) { return 0.0; };
        // 1. A floating 1 m cube of water becomes one closed surface with roughly the right volume, outward normals.
        Apic blob(sp, flat); blob.fillBox(6, 9, 6, 9, 6, 9);
        SurfaceParams srf;
        TriMesh m = reconstructSurface(blob.particles(), sp, srf);
        CHECK(!m.tri.empty());
        CHECK(meshIsClosed(m));
        double mv = meshVolume(m);
        CHECK(mv > 0.6 && mv < 1.4);          // cube is 1.0 m3; blobby kernels round it off
        // Raw (unsmoothed) mesh: also closed, same ballpark.
        SurfaceParams raw; raw.smoothIters = 0; TriMesh mr = reconstructSurface(blob.particles(), sp, raw);
        CHECK(meshIsClosed(mr) && meshVolume(mr) > 0.6 && meshVolume(mr) < 1.4);
        // 2. A lone droplet is below the iso level: no mesh (spray belongs to the particle/droplet stage).
        std::vector<Particle> one(1); one[0].x = 2; one[0].y = 2; one[0].z = 2;
        CHECK(reconstructSurface(one, sp, srf).tri.empty());
        CHECK(reconstructSurface({}, sp, srf).tri.empty());
        // 3. Column surface of a still pool: height ~ 2 m in the interior, floor elsewhere; fixed topology.
        LocalParams bp; bp.nx = 24; bp.ny = 24; bp.nz = 12; bp.dx = 0.25;
        auto wall = [](double x, double) { return x > 5.0 ? 100.0 : 0.0; };
        Apic pool(bp, wall); pool.fillBox(0, 19, 0, 7, 0, 11);
        ColumnSurface cs = columnSurface(pool.particles(), bp, wall, srf);
        double mid = cs.y[(size_t)(cs.gz / 2) * cs.gx + 12];
        CHECK(near(mid, 2.0, 0.15));
        CHECK(cs.wet[(size_t)(cs.gz / 2) * cs.gx + 12] == 1);
        Apic empty(bp, wall); ColumnSurface ce = columnSurface(empty.particles(), bp, wall, srf);
        CHECK(ce.y.size() == cs.y.size() && columnVertices(ce).size() == columnVertices(cs).size());
        bool dry = true; for (auto w : ce.wet) if (w) dry = false; CHECK(dry);
        CHECK(columnMesh(cs).tri == columnMesh(ce).tri);   // identical topology frame to frame
    }

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
