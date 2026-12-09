// Particle -> surface reconstruction for the local solver.
//  * reconstructSurface(): blobby density field + marching tetrahedra -> welded triangle mesh.
//    Topology changes every frame, so it exports as an OBJ *sequence*, not MDD.
//  * columnSurface(): one height per (x,z) column on a fixed grid -> constant topology, so it
//    can be an MDD. Valid for streams/pools/rapids; cannot represent vertical sheets or overhangs.
#pragma once
#include <vector>
#include "tgwater/apic.hpp"

namespace tgw {

struct SurfaceParams {
    double cell = 0.125;          // surface grid spacing (m); typically dx/2
    double radiusScale = 1.5;     // kernel radius = radiusScale * sim dx
    double isoFraction = 0.4;     // iso level as a fraction of the bulk-fluid field value
    int smoothIters = 2;          // Taubin smoothing passes (0 = raw)
};

struct TriMesh {
    std::vector<Vec3> v;
    std::vector<int> tri;         // 3 indices per triangle, counter-clockwise seen from outside
};

TriMesh reconstructSurface(const std::vector<Particle>&, const LocalParams& domain, const SurfaceParams& = {});

struct ColumnSurface {
    int gx = 0, gz = 0; double ds = 0; Vec3 origin{0, 0, 0};
    std::vector<double> y;        // gx*gz heights (world y); dry columns sit on the floor
    std::vector<uint8_t> wet;     // 1 where water was found
};
ColumnSurface columnSurface(const std::vector<Particle>&, const LocalParams& domain, const TerrainFn& floor, const SurfaceParams& = {});
std::vector<Vec3> columnVertices(const ColumnSurface&);   // gx*gz points (x, y, z)
Mesh columnMesh(const ColumnSurface&);                     // fixed topology quads as triangles

double meshVolume(const TriMesh&);                         // signed volume by divergence theorem
bool meshIsClosed(const TriMesh&);                         // every edge shared by exactly two triangles

}  // namespace tgw
