#include <cmath>
#include <cstdio>
#include "tgwater/hydro.hpp"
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

    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
