# Recast and Detour, vendored

| | |
|---|---|
| Upstream | https://github.com/recastnavigation/recastnavigation |
| Version | v1.6.0 (tag `v1.6.0`, released 2023-05-21, the latest release) |
| Commit | `6dc1667f580357e8a2154c28b7867bea7e8ad3a7` |
| Vendored on | 2026-12-23 |
| Licence | zlib, `Copyright (c) 2009 Mikko Mononen` (the file `License.txt`, unchanged) |

- `Recast/` (makes walkable polygons from triangles) and `Detour/` (searches them): the whole upstream directories, byte for
  byte. Their `CMakeLists.txt` are kept so they stay identical; `cmake/recast/CMakeLists.txt` is used instead.
- `SHA256SUMS`: the SHA-256 of each of those 33 files. `scripts/check-recast-vendor.sh` runs that check and also fails on a
  file the list does not have. Each file was also compared with its upstream git blob when vendored: all 33 equal.
- Not vendored: `DetourCrowd`, `DetourTileCache`, `DebugUtils`, `RecastDemo`, `Tests`.

**Local patches:** none. Two things about Detour that `engine/src/navigation/NavMesh.cpp` works around: it trusts a tile's data
completely (so the engine has a file format of its own and checks it), and `dtNavMeshQuery::raycast` never ends when
polygons lead in a circle (so the engine follows a ray itself).

**Upgrading:** replace the files from the new tag, regenerate `SHA256SUMS`, update this file and `THIRD_PARTY_NOTICES.md`. A
baked `.navmesh` file holds polygons, not Detour's data, so it stays readable; a new version of Recast bakes others.
