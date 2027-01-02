# Destructible buildings

A main gun shell breaks a house where it hits. Code: `Environment/TSDestruction` (subsystem, settings,
replicator). Settings: Project Settings > Game > Destructible Buildings (`DefaultGame.ini`).

- The Sumerpur houses are foliage instances. A hit removes that one instance and spawns a Geometry Collection
  (`/Game/TankSimulation/Destruction/GC_House_A`..`G`) in its place. Chunks are pre-cut; a hole follows their edges.
- The shell exists only on the machine that controls the firing tank (`BP_TankWeapon.MC_SpawnProjectile` spawns
  only when locally controlled). A client reports the hit with `ServerReportBuildingHit`; the server keeps the
  list on `ATSDestructionReplicator`, so late joiners get the damage too. Debris is simulated per machine and
  will not land identically.
- Loose pieces shrink away after lying still (the asset's Removal settings).
- Remake a fractured house (editor console, delete the old asset first):
  `TSFractureBuilding <static mesh> <new asset> [pieces]`. Keep `PointSpacing` large in the code: at 10 cm each
  asset was 37 MB instead of 4.
- `TSFindBuildings` (in play) marks the nearest breakable houses.
- Not done: no cap on how many houses break at once.
