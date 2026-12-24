# AzurModManager integration

The launcher's MOD Manager page lists the shared MOD repository, with search,
enabled/disabled filtering, archive/folder import, enable switches, deployment,
refresh and an open-folder action. It also opens the standalone manager, launches
the game with MODs, or launches MODs followed by Cabbird attachment.
The combined action attaches to the PID returned by the manager and checks its
executable directory before calling Cabbird's existing attachment API.

Extract the original AzurModManager 0.1.3 distribution under
`tools/AzurModManager/` beside `CabbirdLauncher.exe`. Preserve the complete
distribution, including its licenses. The launcher build stages
`cabbird-bridge.cjs`, `archive-compat.cjs`, `engine-profiles.cjs`,
`shader-compat.cjs`, `mod-usage.cjs` and `mod-usage-data.json` into that directory.
The manager executable and libraries remain unmodified.

The bridge uses the bundled Electron runtime, the manager's existing launch
function, and the same `mods/`, `resources/bundle/engine/`, and per-user settings
as the manager GUI. Select the game in Cabbird before launching. Import MODs in
either interface. The Cabbird page additionally supports selected engine profiles
under `engines/ssmt-apmi`, `engines/apmiv1` and `engines/reshade-apmi`, plus a
`combined` four-engine compatibility profile. The combined profile records all
four sources but uses one authoritative loader and a checked merged include
configuration; it does not inject four same-named `d3d11.dll` files into one
game process. Selection is saved in `cabbird-engines.json`. The MOD Manager page's
**Show engine warnings** switch saves whether the selected engine displays its
warning overlay. Hidden warnings remain in the engine log. Close the game before
changing either setting; the warning display choice applies at the next launch.
Profiles keep their framework configuration. When a selected profile's loader
lacks required features, the bridge reuses the installed bundled loader;
`PROFILE-NOTES.txt` records the published source and technical validation limits.
Opening the standalone manager first synchronizes Cabbird's selected game path.
The standalone manager continues to use its default bundled engine. MOD loading
is off by default in Cabbird; enable it after installing the external manager.

The Download subpage queries GameBanana's public game-26516 MOD catalog, follows
pagination, displays author requirements and lists all file variants. Downloaded
archives are checked for expected length and ZIP/7z/RAR signatures before import.
The original page remains available for external links and author instructions.
Known APMITTL and APMIStableTextures requirements are imported from the selected
engine's `prerequisites/` package, with duplicate detection and enable restoration.

An installed 7-Zip is located in standard 7-Zip, NVIDIA App or Unity directories
for ZIP/7z/RAR support. Import never runs an archive's installer or launch script.
Running-game changes request 3DMigoto reload only after verifying both the game
and loader paths. A successful send is not visual confirmation. AzurLua changes
require a restart. The interface preserves that restart notice while the game
continues running.

Build using the repository's supported Visual Studio preset and the
`cabbird_launcher` target. Copy the resulting launcher and updated host locale
catalogs into the existing installation, preserving its Core, plugins and user
configuration. Copy the integration modules and usage data listed above beside
AzurModManager.exe.

Bridge syntax, real engine discovery and game preflight can be checked without
launching the game using:

```powershell
$env:ELECTRON_RUN_AS_NODE = '1'
& .\AzurModManager.exe .\cabbird-bridge.cjs inspect D:\AzurPromilia_Game .\inspection.json
```

The MOD launch retains the original manager's administrator requirement. A
successful offline check does not establish game compatibility or simultaneous
render-hook compatibility; both launch modes require an in-game check after the
launcher has been compiled.
GameBanana contains mods without declared engine requirements and mods tied to
specific game hashes. Engine availability and successful deployment cannot
establish compatibility for every individual MOD.
