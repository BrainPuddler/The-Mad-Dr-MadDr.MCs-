# tgwater — water setups for Terragen 4.8

C++17, zero dependencies. Fast streams and waterfalls first; rivers and lakes
share the same pipeline.

    tgwater stream slope=0.12 width=3 --out stream.tgc
    tgwater waterfall height=45 flow=8 --rpc --validate

Two outputs from one recipe: a `.tgc` clip (File > Insert Clip File) and live
node creation through Terragen RPC (JSON-RPC 2.0, TCP 127.0.0.1:36971,
4-byte LE length prefix — verified against Planetside's `terragen_rpc` 0.9.2
source). Numbers come from real hydraulics (Manning velocity, Froude number,
standing-wave wavelength 2πV²/g, weir head, free-fall speed, fetch-limited
waves); art-direction curves are marked HEURISTIC in `src/hydro.cpp`.

## Status / known gaps
- **Untested against a real Terragen.** Node class and parameter names in
  `src/recipe.cpp` are best-recollection. `--rpc --validate` lists every
  parameter Terragen doesn't recognise, so fixing them is a one-file job.
  Exit code 3 = some node/param was rejected.
- The `.tgc` XML layout (attribute-per-param, name-based links) is likewise
  unverified; prefer `--rpc` until a hand-saved clip confirms the format.
- This is a shader-network generator, not a fluid solver.

## Build / test
    cmake -S . -B build && cmake --build build && ctest --test-dir build

## tgwater-hydro — landscape hydrology prototype (renderer-independent)

    tgwater-hydro --ter terrain.ter --out hydro_out
    tgwater-hydro --synthetic 512 --out hydro_out

Pipeline (`src/hydrology.cpp`, no Terragen types): priority-flood depression
filling → D8 flow directions → flow accumulation → watersheds → lakes (filled
minus terrain ≥ min depth) → river segments between heads/confluences with
hydraulic-geometry width/depth → waterfall detection (steps steeper than
`fallSlope`). Each river segment is fed through the same Manning analysis as
`tgwater stream`, and every waterfall row in `waterfalls.csv` includes a ready
`tgwater waterfall ...` command.

Outputs: `rivers.csv lakes.csv waterfalls.csv accumulation.pgm rivers.obj
rivers.mdd summary.txt`. Input: Terragen `.ter` (read + write implemented from
the format as I know it — **unverified against a real export**), raw float32,
or a synthetic terrain.

**MDD renderer test:** `rivers.obj` + `rivers.mdd` is a river-ribbon mesh with
a travelling vertical wave. Load it in Terragen's OBJ reader with MDD point
animation to learn whether that route works before building on it. Coordinates:
x east, y up, z = grid row (south).

Limits: static D8 hydrology, not a dynamic solver; no sea level/outflow
handling beyond "leaves the grid"; river paths are cell-resolution polylines.
The shallow-water and APIC/FLIP stages are not started.

## tgwater-swe — shallow-water solver (CPU reference)

    tgwater-swe --synthetic 160 --seconds 1800 --runoff 3 --out swe_out

Runs the hydrology, pre-fills lakes to their spill level, injects each river
segment's *incremental* catchment discharge at its head (so segment-end flow
matches the hydrology numbers at steady state), then simulates. Scheme:
finite volume, hydrostatic reconstruction (well-balanced: a lake at rest
stays exactly at rest), HLL fluxes, wet/dry handling, semi-implicit Manning
friction, CFL-limited steps, first order. Outputs depth/speed/foam PGMs,
`water.tgsw` (frame cache), and `surface.obj` + `surface.mdd` (animated water
surface over a crop window, same Terragen MDD test route as above).

Tested: lake-at-rest on rough terrain stays still (<1e-6 m/s), dam break
conserves mass and stays positive with a bounded front, steady inflow
converges to outflow = inflow, exact mass balance, bit-identical reruns.

**Honest limits:** first order = diffusive; cells must be several times
narrower than the river for it to be resolved, so mountain streams (1–3 m
wide on 30 m cells) are NOT represented — that is the local APIC/FLIP
solver's job, and `--runoff 3` (100x the realistic 0.03) is only there to
make rivers wide enough to see on coarse test grids. Foam is a static
Froude-number diagnostic, not advected. CPU only; Vulkan port is future work.

### Surface reconstruction (`tgwater-local --mesh-every N`, `--column-mdd`)

Particles → blobby density field (kernel radius 1.5·dx, iso = 0.4 × bulk value)
→ marching tetrahedra → welded, outward-oriented triangles → Taubin smoothing.
Lone droplets fall below the iso level and are deliberately *not* meshed (spray
is a separate stage). Tests: a 1 m cube of water gives a closed surface of
roughly 1 m³ (0.6–1.4 accepted), a lone particle gives nothing, a still pool's
column height is ~2 m.

Two export routes, because Terragen's MDD needs the same vertex count every frame:
- `--mesh-every N` → `mesh/frame_XXXX.obj`: full 3D surface incl. falling
  sheets, **topology changes per frame**, so it is an OBJ *sequence*. Whether
  Terragen can animate an OBJ sequence is untested.
- `--column-mdd` → `surface.obj` + `surface.mdd`: one height per (x,z) column on
  a fixed grid. MDD-compatible, but only for streams/pools/rapids — it cannot
  represent a vertical waterfall sheet or an overhang.
Meshes are open where the water crosses the domain boundary (inflow face, floor).
