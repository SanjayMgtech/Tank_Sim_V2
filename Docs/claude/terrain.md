# Sumerpur terrain (10 x 10 km, Pali district, Rajasthan)

Map: `/Game/TankSimulation/Maps/Sumerpur`. Centre 25.1364 N, 73.1169 E. World X = east, Y = south, 1 unit = 1 cm.
The plain sits near Z = 0 (about 270 m above sea level).

## What is real and what is not

| Part | Source |
|---|---|
| Heights | Copernicus DEM GLO-30, 30 m apart; smoothed to 2.5 m cells. Detail smaller than 30 m is NOT real |
| Colours from the air | Sentinel-2 picture, 10 m per pixel, 23 Oct 2025 |
| Roads, canal, rivers | OpenStreetMap lines |
| Close-up ground | Poly Haven 4K scans (CC0). Real materials, not photographed at Sumerpur |
| River and canal beds, water depth, road banks | shaped by our script - estimated |
| Plants | Poly Haven models (CC0). Lookalikes, not the exact local species. Positions follow the picture and the slope |
| Hedges, trees, crops | where the satellite picture is darker or greener than the 70 m around it |
| Houses (~14,600), streets, railway | places from the picture and OpenStreetMap. House shapes and colours are a general regional type - estimated |
| Poles and wires | estimated, 45 m apart along the bigger roads |
| Speed per surface | estimated (below) |

Needed credits: "Contains modified Copernicus Sentinel data 2025", "Copernicus DEM (c) DLR / Airbus, provided under
COPERNICUS by the European Union and ESA", "(c) OpenStreetMap contributors (ODbL)".

## Ground and tank movement

`UTSTankGroundComponent` (`TankGround` on `BP_TankController_Chaos`, so every tank has it) + data asset
`/Game/TankSimulation/Terrain/Ground/DA_GroundSurfaces`. Edit the numbers there, no rebuild needed.

- **Grip**: the `Friction` of the physical material (`PM_*`). 0.7 is the engine default the tanks were tuned on.
- **RollingResistance**: extra drag, as a fraction of the tank's weight.
- **TurnGrip**: multiplies the steering grip limit.
- **Water** is not here: `UTSTankWaterComponent` does it, see [interior/tank-water.md](interior/tank-water.md). The water meshes carry the actor tag `TSWater`.
- **Bushes and small trees**: the tank drives over them and each one slows it. Big trees and boulders block.
- **Houses** block with exact collision. Poles and rails do not block.
- Ground that is not in the asset (WarZone, Tundra, Desert) changes nothing.

Measured with the T-72, full throttle from standing, up to 425 m or 55 s (2026-12-29). Gentle slopes are included, so
compare the steps, not single km/h:

| Ground | Extra resistance | Friction | Best speed |
|---|---|---|---|
| Tarmac | 0 | 0.70 | 51 km/h, still rising (60 is the top) |
| Old tarmac | 0.004 | 0.68 | 46 |
| Gravel road | 0.012 | 0.60 | 40 |
| Field soil | 0.023 | 0.55 | 39 |
| Dirt track | 0.020 | 0.60 | 33 after only 113 m |
| River sand | 0.047 | 0.45 | 27 |
| Bare rock | 0.035 | 0.62 | 27 after 143 m |
| Field with bushes | 0.023 + plants | 0.55 | 26 |
| River, 48 cm of water on sand | 0.047 + water | 0.45 | 16 |
| Canal, 115 cm of water on mud | 0.075 + water | 0.32 | 13 |

Published for the real T-72: 60 km/h on road, about 35 km/h on dry earth roads, fording 1.2 m without preparation. No
published resistance per surface was found, so the numbers above are tuned estimates.

## Frame cost (VR is the goal)

- The ground shader (`M_Sumerpur_Ground`) has one custom node per layer. It hides tiling by picking random offsets of each
  scan, and skips layers and distances that are not visible. Keep that when editing it.
- Tank brake lamps cast NO shadows: two small lamps with shadows cost about 4.5 ms per visible tank.
- Two eyes at 3664 x 1920 in the town street with one tank, RTX A3000 laptop slowed by its heat guard (2026-12-29):

  | Settings | Frame | Per second |
  |---|---|---|
  | flat-screen settings | 39 ms | 26 |
  | VR settings (`[TankSim.VRGraphics]`, see vr.md) | 17.6 ms | 57 |
  | VR settings, 80 % pixels | 14.0 ms | 71 |

  A 72 Hz headset needs 13.9 ms, so this laptop just reaches it at 80 % pixels, without the headset software's own load. All plants, grass and houses together cost only 1-2 ms.
  Tried and not worth it: volumetric fog, screen reflections, softer shadow edges (under 0.5 ms each).
- The graphics card is the limit. On the game thread the tank's own Blueprint tick is the largest part, about 3.4 ms per tank.
- `vr.InstancedStereo` is not switched on in this project. Turning it on recompiles every shader once.

## Rebuilding it

Source data and scripts are in `Saved/TerrainSource/` (NOT in git - back it up). Order:

1. `prep.js` - heights, 8 layers, water levels. `place.js` - water meshes and plant positions.
2. `assets.py` - imports textures and plants (once).
3. `build_a.py` - materials, grass, physical materials. `build_g.py` does only the ground material and grass types.
4. `build_m.py` - a new level with ground, water, plants, spawns and sky. Delete the old `Sumerpur.umap` first.
5. `houses.py` (in Blender) then `fill_a.py` - houses, poles, wire, rail and their materials (once).
6. `fill.js` then `fill_m.py` - works out and places hedges, trees, houses, poles, rails. Replaces ALL placed plants.
7. `grass_m.py` (`TSBuildGrass`) - **after every change to the ground material**: where grass grows is stored in the map.

Editor-only commands behind it (`Environment/TSTerrainImport.cpp`): `TSImportTerrain`, `TSImportMesh`,
`TSSetSimpleCollision`, `TSBuildGrass`.

Traps:
- A ground material whose GRASS shader fails to compile still looks right; only the grass stays bare or stale. `TSBuildGrass`
  reports it as FAILED; search the log for `Material.ush` errors.
- Run steps 3 and 4 in SEPARATE editor sessions. Importing the landscape in the session that built the material crashes
  inside the renderer.
- Leafy Nanite meshes need `ShapePreservation = PreserveArea`, or trees look bare from 20 m.
- `MaterialEditingLibrary.delete_all_material_expressions` skips every other node (it edits the list it walks). Repeat until
  `get_num_material_expressions` is 0. A leftover water or grass output node means the material does not compile, and the
  ground shows the grey checker material.
- Water triangles must face UP: collision is one-sided, and the tank looks for the surface from above.
- Tests on this map need care for memory and heat: about 225 MB of map and 1 GB of textures and plants.
