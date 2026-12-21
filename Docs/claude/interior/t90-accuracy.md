# How accurate is the T-90 interior, and what it needs

Index: [README.md](README.md). Facts about the asset: [t90.md](t90.md). Plan for making it work: [controls-plan.md](controls-plan.md).
Measured 2026-12-21 from every part's vertices in `T90_Crew_Rig.blend` (Blender metres, +Y = forward, +X = right) and
the live T-90 Blueprint. The "real T-90" column is general public knowledge of the T-72/T-90 family, not drawings -
treat it as a guide, not a spec.

## Layout - right
| | Model | Real T-90 | Verdict |
|---|---|---|---|
| Crew | driver front centre in the hull; gunner left of the gun; commander right | same, 3 crew, no loader | ✅ |
| Gun breech | `SM_Ochre_Case/Cowl` on the centre line between the turret seats | breech between gunner and commander | ✅ |
| Driver periscopes | 3 (`SM_Driver_Glass_Left/Centre/Right`) | 3 (centre one swaps for a night device) | ✅ |
| Driver controls | 2 steering levers, 2 pedals, 7-dial panel, 12 pilot lamps | 2 levers, **3 pedals** (clutch, brake, gas), **gear lever**, gauge panel, warning lamps | 🟡 clutch + gear lever missing |
| Gunner sights | two eyepieces side by side, 31 cm apart | day sight (1G46) + night/thermal sight beside it | ✅ two monocular sights, not a binocular |
| Gunner controls | knurled knob, handset, gauge, 71-piece button wall | **two-handle control panel under the sight** (twist = traverse, tilt = elevate, thumb triggers fire), ammo selector, backup hand cranks | ✅ two-handle yoke added 2026-12-21 (`Gunner_Yoke`), not wired to aim yet |
| Commander | twin-eyepiece sight + one periscope, two hand grips under the sight, crank, toggle bank, small dial, display | sight with handles, cupola traverse, target-designation override, display (T-90M) | ✅ good match |
| Autoloader | `SM_Spine_Base` block on the floor centre line | ammunition carousel under the turret floor | 🟡 no carousel, fine to leave |

## Size - wrong in Unreal
- The model itself is life size: seat cushion 42 cm off the floor, sight eyepieces 112 cm, turret ring 2.4 m
  (real ≈ 2.2 m), driver bay 1.6 m long.
- The T-90 exterior is life size too (hull 3.64 m wide; real 3.78 m).
- Until 2026-12-21 `Tank_SkeletalMesh` was placed at **scale 0.515**, so in game the cabin was half size (then driver bay 0.55 / basket 0.65, and since the same day REAL SIZE, crew-only - see the end of this section). A VR crew member's head is
  in a 1.24 m turret, the lever tips sit 30 cm from the eye, and the gunner's sight is at knee height for a real
  person. Desktop crews never notice; VR crews will.
- **Scaling it up as one piece pushes it out of the tank** - measured 2026-12-21 by testing a sample of interior
  vertices (every 6th, 11,331 points) against the `SK_T90` exterior skin with GeometryScript `is_point_inside_mesh`
  (script idea: copy both skeletal meshes to DynamicMeshes, BVH the exterior, transform the interior points by the
  `Tank_SkeletalMesh` placement):
  | Scale (current placement) | Points outside the hull skin | Where |
  |---|---|---|
  | 0.515 (today) | 0% | - |
  | 0.7 | 4.6% | driver bay roof and sides |
  | 0.9 | 15% | driver bay; turret roof starts |
  | 1.0 | 24% | driver bay, turret roof |
  The model's cabin is roomier than the real one (the real T-90 is famously cramped, with thick armour inside the
  skin), and the driver bay is the worst part: it is modelled too tall for the T-90's low hull front.
- Tested separately, each part has its own limit, with its own best position:
  turret basket up to **0.85** (7 of 7,661 points out, at today's position), driver bay up to **0.75** (0 out when
  moved 39 cm back and 23 cm down from today's placement). They are one mesh, so **one scale cannot satisfy both**.
- **The split already exists in the skin weights**: every driver-bay vertex is on `Root` (20,804 verts, mesh y
  -244..-66) and every turret-basket vertex on `Turret` (45,573 verts, mesh y -65..175); nothing straddles the line.
  The basket already turns on its own past the driver bay, so the two never had to meet exactly.
- Moved as ONE piece, lowered: scale **0.65** at (10, 0, 50) has 1 point out, 0.7 at (19, 0, 50) has 15, 0.75 has 64.
  ⚠ But one piece also moves the turret pivot off the turret axis (0.65 at x=10 puts it 23 cm off), so the basket
  would swing sideways as the turret turns. Today's 0.515 placement was 6.6 cm off.
- **Two more constraints the per-part numbers above missed** (`fit4.py` in the session scratchpad, 2026-12-21):
  1. The basket must turn about the **exterior turret axis** (`turret` socket, tank x = -3.2), so its centre is fixed.
  2. The basket and the driver bay must not pass through each other. At 0.515 they meet at x ≈ 52. The "driver 0.75 +
     basket 0.85" idea put the driver bay's rear wall at x ≈ 30 and the basket's front at x ≈ 98: **50-70 cm of overlap**
     at every height. So that plan was wrong, and was not applied.
- **What fits** (sample every 18th vertex; basket tested at yaw 0..315 every 45°):
  driver bay **0.55** at (60, 0, 60) - 0 points outside, rear wall at x = 96. The driver bay cannot go much bigger: it
  is pinned between the glacis and the basket (0.6 already has 15 points out at the same spot).
- **3. The skin test misses parts INSIDE the skin.** Basket 0.80 passed it, but in game the exterior turret's own ring
  (`T90A_Tower`, 67-85 cm from the axis at z 140-190) cut across the back wall as a dark band. A radial test
  (`ring2.py`: any exterior point inside the basket's wall radius at its height) gives the real limit: **0.65 at pivot
  z 54-56 is clean**; 0.67 has 18 clashing points, 0.70 has 58, 0.80 has 393. Pivot higher than z 58 also touches.
  Final: basket **0.65** centred on (-3, 0, 55) - 0 outside the skin at every yaw, 21 cm clear of the driver bay;
  renders from both turret seats show clean back walls.
- **Applied 2026-12-21** (see [t90.md](t90.md) Placement): component (60, 0, 60) at 0.55; `Turret` bone scale 1.1818
  and translation (0, 59.545, -12.591) in `ABP_T90_Crew_Interior`. No Blender change, no split. Bigger than this needs a
  smaller basket modelled in Blender, or a bigger exterior turret ring.
- ✅ **Superseded the same day: real size, crew-only.** In the headset 0.55 "felt cramped". The interior is now at scale 1
  and the clash no longer matters: it is drawn only for its own crew, and their eye view hides the hull
  (`CrewOnlyInteriorComponents`, [crew-stations.md](crew-stations.md)). Nobody outside sees it poke through. The
  measurements above still describe what fits INSIDE the hull, if a shared view is ever needed again.
- ✅ **Roof** (2026-12-21): `SK_T90_Crew` has no roof - the roof plates and hatch lids (`SM_*_Roof`, `SM_*_Cover`,
  Blender collections "09 Overhead" and "OPTION | Closed covers") were exported as `SK_T90_Crew_Covers`, which nothing
  used, so looking up showed sky and the turret's outside stowage. Now on the T-90 as `Tank_SkeletalMesh_Covers` (see
  [t90.md](t90.md)); renders from all three seats show a closed roof. A thin sliver of light still shows between the roof
  edge and the turret ring from the gunner's seat looking back and up.
  - The turret stations ride the bone and scaled with it (checked in PIE).
  - `DriverScreen` was moved to the matching spot, and `LeverPullDistance` was set to 10.38.
  - Still owed: `DriverSeat` -> (136.6, 0.7, 109.4) is a human edit (inherited override).
- The check is against the outer skin only. Nothing tests that the interior is not too SMALL for its space
  (gaps), and only a look from outside proves nothing shows through.

## What it needs, in order
1. ✅ **Scale and fit** in Unreal (done 2026-12-21, above). Left: `DriverSeat` (human), a headset look, and a look
   from outside for show-through.
2. ✅ **Gunner control handles** (2026-12-21): new `Gunner_Yoke` (housing + 2 grips, one bone) under the sight -
   [t90.md](t90.md) skeleton section.
3. ✅ **Moving parts for gauges and switches** (2026-12-21): 20 bones for needles, toggles, knobs, commander grips.
   Lamp lenses got no bones - they light up as UE components (plan A3).
4. Nice to have: clutch pedal and gear lever for the driver; an ammunition carousel ring.

## Re-import rules (when the `.blend` changes)
- Work on a copy of `T90_Crew_Rig.blend`; keep the user's original untouched.
- Keep every existing bone name, or the AnimBP and the `LeverHandle_*` sockets lose their bones.
- Re-import onto the existing `SK_T90_Crew` and `SK_T90_Crew_Skeleton` (new bones merge in); do not import a new
  asset. Then confirm the sockets and the 6 AnimBP nodes still resolve.
- ⛔ **Export in CENTIMETRES, exactly like the original FBX** - `export_fbx_cm.py` in `Downloads\T90_Crew_Rig_v2\`:
  scale the armature + its meshes x100 and apply, then `global_scale=0.01, apply_unit_scale=False,
  apply_scale_options='FBX_SCALE_ALL', axis_up='Z', axis_forward='-Y', use_triangles=True, mesh_smooth_type='FACE'`.
  Blender's defaults (metres) import with **`Root` scale 100** and child bones in metres - the old bones look fine
  (the skeleton keeps their old pose) so only a `get_bone_ref_pose` on the MESH shows it. A scaled Root breaks the
  AnimBP's Turret scale trick. Check the header first: UnitScaleFactor ~1, Up Z, Armature node with no `Lcl Scaling`,
  `Turret` T (0, 3.5, 55) (parse with Blender's `io_scene_fbx.parse_fbx`).
- How (Python, no dialogs): `asset_import_data.scripted_add_filename(<new LOD0>, 0, '')`, then
  `InterchangeManager.get_interchange_manager_scripted().reimport_asset(mesh, ImportAssetParameters(is_automated=True))`,
  then `SkeletalMeshEditorSubsystem.import_lod(mesh, 1|2, <fbx>)` - the base reimport keeps the OLD LOD1/2.
- ⛔ **Undoing a bad import:** `reload_packages` on a DIRTY package opens a Yes/No modal (human click, MCP frozen).
  Reload mesh + skeleton together, and the still-loaded bad mesh re-adds its bones to the freshly reloaded skeleton
  ("missing bones ... will be added now"); reload the skeleton a second time (not dirty, no modal) to get it clean.
