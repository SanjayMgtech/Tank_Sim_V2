# Environment: Ultra Dynamic Sky + the host ENVIRONMENT panel

_Ultra Dynamic Sky (UDS) / Ultra Dynamic Weather (UDW), and how the host changes time, weather and every exposed setting at runtime for all players._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## The content (2026-12-17)
- UDS v9.3A lives in `Content/UltraDynamicSky` and is **git-ignored** (570+ MB, like `Plugins/UIWS`).
  Every PC copies it in by hand. A map that holds the sky actors (WarZone does) loads without them on a
  PC that lacks the folder - the sky is simply missing.
- First editor launch after copying it crashed in `AudioFormatBink` while compressing the UDS sound waves.
  The second launch was fine. Expect it once per fresh copy.
- WarZone: `Ultra_Dynamic_Sky` and `Ultra_Dynamic_Weather` placed at (0,0,-180); the old DirectionalLight,
  SkyLight, ExponentialHeightFog and BP_Sky_Sphere were removed (UDS README). The PostProcessVolume was
  kept. Desert / Tundra still use their old sky - add UDS there the same way if wanted.

## Runtime control - how it fits together
| Piece | Role |
|---|---|
| `UTSEnvironmentCatalog` (`DA_EnvironmentCatalog`, UI/Host) | the list of controllable settings: name, category, kind, range, tooltip, setter/refresh function. **Captured in the editor** because a packaged build has no property metadata. |
| `UTSEnvironmentComponent` | on `ATSGameState` (C++ subobject - the GameState is pure C++). Server holds a replicated `TArray<FTSEnvSetting>` (target, property, value text); every machine applies it to its own local UDS/UDW. Re-applied a few times after BeginPlay for late joiners and actors that spawn late. |
| `ServerHostSetEnvironmentValue` / `ServerHostChangeWeather` | on `ATSTankPlayerController`, re-checked with `IsMatchHost()` |
| `UTSEnvironmentPanelWidget` (`WBP_HostEnvironmentPanel`) | dock drawer, key **4**: time slider, weather preset + transition seconds, category dropdown + search over every setting. Rows are `WBP_EnvironmentPropertyRow`. |

- **Weather goes through UDW's own `Change Weather`** (a reliable server event with RepNotify weather), so
  UDW replicates the transition itself; the component only calls it on the server.
- Values are set by reflection (`ImportText_InContainer`) and then UDS's refresh function runs: the
  matching `Static Properties - <Group>` function if there is one, else `Update Static Variables`, plus
  `Update Active Variables`. A setter function (`Set Cloud Coverage`, `Change Sky Mode at Runtime`, ...) is
  preferred when the catalog found one. `SetterOverrides` / `RefreshOverrides` on the catalog fix up
  the ones auto-detection gets wrong (Time of Day -> `Update Active Variables`).
- UDS BP variable names contain spaces ("Time of Day", 0-2400). Do not port them; they are addressed by name.

## Rebuilding the catalog after a UDS update
Open `DA_EnvironmentCatalog`, press **Rebuild From Ultra Dynamic Sky** (CallInEditor), save. It reflects
every instance-editable property, skips `ExcludedCategoryWords` (editor-only, cinematics, volumes...),
and finds the weather presets with the Asset Registry. Last run: ~796 settings, 13 presets.

## Still owed a human test
Host on WarZone: open ENVIRONMENT (4), drag the time, change weather (and a client sees it), change a
few settings in different categories (some need their group's refresh to show), late-join client gets
the current state. Nothing here has been run in PIE.

## ⚠ Monolith `set_widget_property` raw_mode writes colours as transparent black
Setting `SliderBarColor`, `WidgetStyle.TextStyle.ColorAndOpacity` etc. with `raw_mode` reported success
and stored `(0,0,0,0)` - the value boxes showed black text and the sliders vanished. Colours on these
widgets were set again from Python (`set_editor_property` on the `WidgetTree.<name>` template, then
compile + save) and read back. Read back any colour set through MCP; `set_text` / `set_brush` are fine.
