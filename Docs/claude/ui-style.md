# UI style: every panel looks like the Crew Assignment console

_The house look for all screen-space UI, taken from the host lobby console (`UTSRoleDebugWidget`). Read before building or changing ANY widget._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## ⭐ Rule (set by the user, 2026-12-16)
**All UI follows the look of the CREW ASSIGNMENT console.** A new panel, and any panel that is touched, uses
the same colours, fonts, shapes and layout patterns. Do not invent a palette for a new widget. Do not
restyle the console itself to suit a new widget; the console is the reference.

(This does not override "no unrequested restyle": an existing panel that does not match is brought in line
only when it is being worked on or when the user asks. Fixing a panel's function is not licence to restyle
it in some OTHER direction.)

## Where the look lives - reuse it, never copy the numbers
- **`FTSLobbyConsoleStyle`** (`UI/TSRoleDebugRowWidget.h`): every colour and size. The console's Widget
  Blueprint (`WBP_HostLobbyConsole`, Class Defaults > ConsoleStyle) may override it.
- **Read the LIVE style**, so a Blueprint change restyles everything: `ATSTankPlayerController::GetLobbyConsoleStyle()`
  answers the console instance's style, else the console class defaults, else the C++ defaults.
- **`TSLobbyConsoleUI`** builders: `MakeRoundedBrush(Colour, Radius)`, `ApplyButtonColor(Button, Base, Style)`
  (normal / hover x1.45 / pressed x0.75 / disabled, rounded, padding 8x3), `SetFont(Text, Size, bBold, LetterSpacing)`.
- Every button: `UTSRoleDebugRowWidget::MakeButtonNonFocusable` (a focusable button eats WASD).

## The look, element by element
| Element | How |
|---|---|
| Panel | `PanelColor` (near-black, 93% opaque), rounded `CornerRadius + 4`, no padding; 24 px from the screen edge |
| Header bar | `HeaderColor`, rounded `CornerRadius + 4`, padding 16 x 12 |
| Title line | 4 px wide `AccentColor` (amber) bar, then the title in CAPS, `TitleFontSize` bold, letter spacing 80, `TextColor` |
| Badge (right of title) | rounded pill (radius 10), padding 10 x 3, text `FontSize - 1` bold, spacing 100; fill = the state colour at low alpha |
| Subtitle | `FontSize - 1` regular, `MutedTextColor`, parts separated by ` · `; indent 14 |
| Section label | CAPS, `FontSize - 1` bold, letter spacing 150, `AccentColor`; padding 16 left, 14-16 above, 6 below |
| Card | `CardColor`, rounded `CornerRadius`; a 4 px stripe across the top in the team / side colour; inner padding 12 x 8-10 |
| Card title | `FontSize + 2` bold, spacing 100; detail line under it `FontSize - 1` muted |
| Field label | CAPS, `FontSize - 3` bold, spacing 80, muted (DRIVER / GUNNER / CMDR) |
| Field value | `FontSize` regular `TextColor`; "empty" style values muted |
| Buttons | `ApplyButtonColor`: `ButtonIdleColor`; the CURRENT value `ButtonSelectedColor` (green); unavailable `ButtonBlockedColor`; destructive actions `DangerColor`/blocked red; labels CAPS `FontSize - 3` bold spacing 60 |
| Main action | full width, `StartMatchColor`, padding 16 x 9, label `FontSize + 2` bold spacing 120 |
| Body text | `FontSize`, muted for hints and empty states, wrapped |
| Teams | `TeamColors` A blue, B red, C green, D yellow (`GetTeamColor`); `NoTeamColor` grey. OPFOR / hostile = `DangerColor` |

## Drawing over the world (NativePaint)
Labels, banners and markers painted over the 3D view use the same palette: `PanelColor` backing with a
rounded brush, `TextColor` / `MutedTextColor` text, `AccentColor` for "what to do now", team colours for
sides. Bold for titles, regular for detail.

## Host screen layout - the dock (2026-12-16)
The host's panels are drawers, opened and closed from one dock (`UTSHostDockWidget`) at the bottom centre:
`[CREW 5/12] [AI TROOPS 3 TANKS] [COMMAND NET OFF] [ENVIRONMENT 12:00] | [CLEAN HUD]`, keys **1 / 2 / 3 / 4** and **H**.
- ENVIRONMENT (2026-12-17) is the one RIGHT-side drawer: it slides off the right edge and sits below COMMAND NET
  when both are open. See [environment.md](environment.md).
- Panels slide off their screen edge; the dock is the ONLY way back (edge tabs were tried and removed: they
  duplicated the dock and overlapped panels). CREW ASSIGNMENT and AI TROOPS share the top-left (AI beside
  the console); if they do not fit side by side, the one just opened wins.
- **A click on UI is never a map click.** `UTSHostDockWidget::IsCursorOverUI()` (dock bar, any open panel's
  rectangle, or a dropdown open in the last 0.25 s) gates the AI tool's world clicks and its cursor marker,
  through `ATSTankPlayerController::IsCursorOverHostUI()`. A new panel that takes world clicks uses it too.
- **One task at a time.** A panel never shows two jobs (e.g. "new troop" and "selected troop") at once, and
  instructions appear in ONE place - the hint line - not also in a banner or the panel.
- CLEAN HUD slides everything away and hides the AI map markers; again (or opening a panel) restores.
- **One hint line** above the dock: the hovered control's hint, else what to do next, else the shortcuts.
  New host controls register a hint (a `Hints` map + `GetHoveredHint()`) instead of a tooltip, and do not
  add their own "hover for help" lines.
- The dock moves a panel's visible content (`GetDrawerContent()`), never the panel widget, so the AI tool
  keeps drawing its map overlay while closed. Host only, flat screen only; it hands panels back unmoved
  when it goes (VR, travel).
- Choices from a list use `UTSConsoleDropdown` (console-styled `UComboBoxString`, not focusable), not
  click-to-cycle buttons.

## Panels and status
| Panel | Matches? |
|---|---|
| `UTSRoleDebugWidget` (CREW ASSIGNMENT) | the reference |
| `UTSHostAIPanelWidget` (AI TROOPS) | yes (2026-12-16) |
| `UTSHostVoicePanelWidget` (COMMAND NET) | yes (2026-12-16) |
| `UTSEnvironmentPanelWidget` (ENVIRONMENT) | yes (2026-12-17) - built in `WBP_HostEnvironmentPanel` / `WBP_EnvironmentPropertyRow` (BindWidget), not in code |
| `UTSVoiceChannelPanelWidget` (commander RADIO) | yes (2026-12-16); a WBP-authored tree keeps its own layout but gets the button colours |
| `UTSVisionModeSelectorWidget` | yes (2026-12-16); its `IdleColour` / `SelectedColour` properties were retired for the style |
| `UTSDriverPanelWidget` | yes (2026-12-16); on a world-space component with no owning player it uses the C++ style defaults |
| `UTSSessionBrowserWidget` map picker | already built from the style |
| `UTSLoadingScreenWidget` (hosting or joining a session) | yes (2026-12-31) - `WBP_LoadingScreen` (BindWidget); `UTSMapLoadSubsystem` loads the map behind it, then travels |
| `UTSHostDockWidget` (dock + hint line) | yes (2026-12-16) |
| `WBP_Login`, `WBP_SessionBrowser`, `WBP_SessionListEntry` (main menu) | yes - restyled in the Widget Blueprints 2026-09-24 (commit b217bed); loading badge in C++ (4420230) |
| `WBP_TeamSelection`, `WBP_RoleSelection` | old look, but UNUSED: shown only with `bAutoShowSelectionUI` (off by default); the console replaced them |
| Commander screen, radar, attitude, vision feed, crew HUDs | instruments, not panels - keep their own drawing, but use these colours for any text panel added to them |

**A selected / current choice is `ButtonSelectedColor` green everywhere** (team, seat, radio channel, vision
mode, placing mode). The old blue and orange "selected" tints are gone.
