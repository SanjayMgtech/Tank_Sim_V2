# Tank interior and crew - index

Start here for anything inside a tank: seats, stations, the interior mesh, driver levers and pedals, VR hands.
The hard rules in the root [CLAUDE.md](../../../CLAUDE.md) apply. Replaces the old `crew-tank.md` and
`vr-hands-driving.md` (2026-12-21); every fact from them lives in one of the files below.

## Which tank has what
| Tank | Interior mesh / AnimBP | Driver controls | VR lever grab | Panels |
|---|---|---|---|---|
| **T-90** (default team + AI tank) | `SK_T90_Crew` / `ABP_T90_Crew_Interior`, real size, crew-only | animated from drive input (measured) | yes, confirmed in a headset 2026-12-21 | `CommanderScreen`; live dials instead of a driver panel |
| VK1602 | `Tank_Interior_Baked` / `ABP_VK1602Leopard_Interior` | animated (measured pose pairs) | yes | `DriverPanel`, `CommanderScreen` |
| other four | none | - | - | - |

## Files - one topic each, read the one you are touching
| File | Covers |
|---|---|
| [crew-use-cases.md](crew-use-cases.md) | what each crew member does with the interior, status per tank, what is possible next |
| [t90-accuracy.md](t90-accuracy.md) | how close the T-90 interior is to a real one, the scale problem, what it needs |
| [controls-plan.md](controls-plan.md) | plan for gauges, switches, gunner handles and commander grips; how aim and fire work today |
| [t90.md](t90.md) | T-90 interior facts: skeleton, placement, AnimBP, stations, measured positions, gaps |
| [vk1602.md](vk1602.md) | VK1602 interior facts: skeleton, pose pairs, sockets, baked textures |
| [driver-controls.md](driver-controls.md) | levers + pedals end to end: input -> drive -> pose, Stick/Levers mode, grab and pull, per-tank checklist |
| [vr-hands.md](vr-hands.md) | hand meshes, finger poses, poke, hand tracking, haptics, the held hand, context-priority trap |
| [crew-stations.md](crew-stations.md) | seats and stations, turret attach, station view captures (cost contract), VR gunner aim |
| [crew-input.md](crew-input.md) | role input contexts, UE 5.7 IMC trap, `bRequiresControllerForInputs`, test traps |
| [tank-water.md](tank-water.md) | Water on every map: slowing by depth, splashes, ripples |

Related elsewhere: [vr.md](../vr.md) (play modes, XR bindings), [commander-screen.md](../commander-screen.md),
[testing.md](../testing.md) (`TankSim.*`, two-process runs), [ui-style.md](../ui-style.md).

## Three facts that save the most time
- **The interior is a separate skeletal mesh** (`Tank_SkeletalMesh`, its own skeleton and AnimBP), not the hull.
  Each tank's interior is rigged differently, so control data is per tank Blueprint.
- **Everything visible follows the REPLICATED `CurrentDriveInput`**, so every crew member sees the same levers.
  Only the driver's own held lever is drawn from the hand ([driver-controls.md](driver-controls.md)).
- **Placement is Blueprint data** (RULE 8): seats/stations are scene components found by name; sockets go on the
  skeleton. An inherited component override on a child Blueprint is human-only (root CLAUDE.md table).
