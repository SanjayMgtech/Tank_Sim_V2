# Tank in water - slower, splashes, ripples

Index: [README.md](README.md). Added 2026-12-17.

- UIWS is a **gitignored** code plugin (`Plugins/UIWS`, 500+ MB) - copy it to each PC by hand. WarZone has one pond
  (`UIWS_Pond` + the required `UIWS_Manager`, Outliner folder `Water`).
- **Ripples** = UIWS's `UIWSInteractor` component on the tank: CustomDepth (stencil 1) on every mesh of the owner while it
  moves faster than 50 cm/s. The sim window is centred on player pawn 0, so a tank far from the local player gets no ripples.
- **Slowing + splashes** = `UTSTankWaterComponent` (`Tank/TSTankWaterComponent.*`), the ONLY place water affects a tank, on every map.
  `TankWater` on `BP_TankController_Chaos`, so every tank has it (2026-12-31; before, only the T-72 and T-90 did).
- Every `CheckInterval` it traces down at the four track corners. Water is a `UIWSWaterBody`, or any actor tagged `TSWater` that blocks only
  Visibility (Sumerpur's river and canal). Depth = water above the track bottom, averaged over the four corners.
- Slowing: drag from depth and speed, on the server (`ComputeDragNewtons`). It replaced the fixed 60 % speed cap. Pushing back on the hull is
  shared with the ground: `UTSTankGroundComponent::ResistMovement`.
- Splashes run on every machine; no replication. UIWS water uses its own `SplashAtlocation`; `TSWater` gets the plugin's same effect, spawned here.
- **Reflection only** (`/Script/UIWS.UIWSWaterBody`): a clone without the plugin builds, and water still slows the tank; only splashes are missing.
- No splashes under `-nullrhi`: UIWS uses the spawned effect without a null check and crashed the host (2026-12-24).
- `UIWSInteractor` (ripples) is only on the T-72 and T-90, and only UIWS water shows ripples.
- Seen in play 2026-12-31 (T-72, full throttle): Sumerpur river 16 km/h, canal 11, WarZone pond 14 km/h in 1.1 m.

**Known faults:** bow splashes land ahead of the hull, because the probe points come from the mesh bounds, which include the gun barrel. The effect
looks like a thin white net rather than spray; a larger `SplashStrengthScale` (8 and 16 tried) does not help. Not checked in a headset or for VR cost.

**Testing trap:** never use the console `set` command on this component in a running game: the editor rebuilds the tank endlessly.
