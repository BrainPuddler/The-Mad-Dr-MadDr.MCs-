// Renderer-independent landscape hydrology on a regular heightfield.
// No Terragen types in here: input is a grid of metres, output is plain data.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tgw {

struct Heightfield {
    int w = 0, h = 0;
    double cell_m = 30.0;          // metres between samples (square cells)
    std::vector<double> z;         // row-major, metres; z[y*w+x]
    double at(int x, int y) const { return z[(size_t)y * w + x]; }
};

struct HydroParams {
    double lakeMinDepth_m = 0.25;       // filled-minus-terrain depth that counts as a lake
    double riverMinCells = 200;         // upstream cells needed to be a river
    double specificDischarge = 0.03;    // m3/s per km2 of catchment (mean runoff)
    double fallSlope = 0.5;             // drop/run of a single step that counts as a fall
};

struct Hydrology {
    int w = 0, h = 0; double cell_m = 0;
    std::vector<double> filled;         // depression-filled surface
    std::vector<int8_t> dir;            // D8 index 0..7, -1 = outlet (leaves grid)
    std::vector<double> acc;            // upstream cell count (incl. self)
    std::vector<int32_t> watershed;     // id of the outlet cell each cell drains to
    std::vector<int32_t> lakeId;        // -1 or index into lakes
};

struct Lake { int id; double level_m, area_m2, volume_m3, maxDepth_m; int cells; int spillCell; };

struct Vec3 { double x, y, z; };        // x east, y up, z south (grid row direction)

struct RiverSegment {
    int id;
    std::vector<Vec3> pts;              // world metres, y = filled surface elevation
    double discharge_m3s, width_m, depth_m, slope, length_m;
    int downstream = -1;                // segment id it joins, -1 = leaves grid
};

struct Waterfall {
    int segment; Vec3 top; double height_m, width_m, discharge_m3s;
};

struct HydroResult {
    Hydrology grid;
    std::vector<Lake> lakes;
    std::vector<RiverSegment> rivers;
    std::vector<Waterfall> falls;
};

HydroResult analyze(const Heightfield&, const HydroParams& = {});

// Deterministic test terrain: tilted fBm with a carved valley. n x n cells.
Heightfield syntheticTerrain(int n, unsigned seed, double cell_m = 30.0);

// Terragen .ter (little-endian, int16 ALTW). Throws std::runtime_error.
Heightfield readTer(const std::string& path);
void writeTer(const std::string& path, const Heightfield&);
Heightfield readR32(const std::string& path, int size, double cell_m);

// Geometry + animation for renderer tests. Triangle ribbons along rivers.
struct Mesh { std::vector<Vec3> v; std::vector<int> tri; std::vector<double> flowParam; /* metres along river */ };
Mesh riverRibbons(const HydroResult&);
void writeObj(const std::string& path, const Mesh&);
// Lightwave MDD (big-endian): frames x points, travelling vertical wave along flow.
void writeMddWave(const std::string& path, const Mesh&, int frames, double fps, double amp_m, double speed_ms, double wavelength_m);

// Streaming MDD writer for caches too big to hold in memory. Frame count must be known up front.
class MddWriter {
public:
    MddWriter(const std::string& path, int frames, int points, double fps);
    ~MddWriter();
    void append(const std::vector<Vec3>& pts);   // exactly `points` entries per call
    int written() const { return n_; }
private:
    std::FILE* f_; int frames_, points_, n_ = 0;
};

}  // namespace tgw
