# Tank in UIWS water - splashes, ripples, slower

Index: [README.md](README.md). Added 2026-12-17.

- UIWS is a **gitignored** code plugin (`Plugins/UIWS`, 500+ MB) - copy it to each PC by hand. WarZone has one pond
  (`UIWS_Pond` + the required `UIWS_Manager`, Outliner folder `Water`).
- **Ripples** = UIWS's `UIWSInteractor` component on the tank: CustomDepth (stencil 1) on every mesh of the owner while it
  moves faster than 50 cm/s. The sim window is centred on player pawn 0, so a tank far from the local player gets no ripples.
- **Splashes + speed** = `UTSTankWaterComponent` (`Tank/TSTankWaterComponent.*`): every `CheckInterval` it traces down at
  the four track corners; a first hit on a `UIWSWaterBody` means wading. Calls `SplashAtlocation` on the bow pair (stern at
  `TrailingSplashFraction`), and scales `MaxSpeedKMH` by `WaterSpeedMultiplier` while in water (restored on exit/EndPlay).
  Runs on every machine; no replication.
- **Reflection only** (`/Script/UIWS.UIWSWaterBody`): the game module does not depend on UIWS, so a clone without it builds
  and the component disables itself with a log.
- No splashes under `-nullrhi`: UIWS uses the spawned effect without a null check and crashed the host (2026-12-24).
- `SplashStrengthScale` 3 makes splashes tank-sized. Only `BP_T90_Controller_Chaos` has the two components so far.
- Built; **not yet seen in play.**
