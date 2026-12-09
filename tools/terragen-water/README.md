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
