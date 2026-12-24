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

The build also includes the self-contained `engines/combined/` compatibility
assembly. Its immutable files are selected by `cmake/StageModEngine.cmake`:
one XXMI 1.4.5 loader, common APMI rules, the locally adapted APMIv1 0.32
framework, a shared F6 binding, and AzurLua. A fixed, SHA-256-checked official
AzurModManager 0.1.3 source archive supplies the unmodified loader, Lua runtime,
common rule and licenses; no Manager application modules are taken from that
archive. The build and `GameRuntime` install use the same assembled file set.
`combined-engine/cabbird-engine.json` records the exact versions and sources.
The package uses only paths inside `combined/` and does not require the other
three profile directories. Select **Four-engine compatibility** after installing
the external Manager. The standalone Manager still uses its own bundled engine.

The requested local assembly includes APMIv1 sources whose supplied archive has
no license or public source URL. Their rights are retained separately; the
archive alone does not establish permission to redistribute the framework.
See `combined-engine/THIRD-PARTY-NOTICES.md` for the source record and the exact
corresponding source for the GPL loader.

The bridge uses the bundled Electron runtime, the manager's existing launch
function, and the same `mods/`, `resources/bundle/engine/`, and per-user settings
as the manager GUI. Select the game in Cabbird before launching. Import MODs in
either interface. The Cabbird page additionally supports selected engine profiles
under `engines/ssmt-apmi`, `engines/apmiv1` and `engines/reshade-apmi`, plus a
`combined` four-engine compatibility profile. The combined profile uses one
authoritative loader and includes shared ReShade and SSMT rules once;
it does not inject four same-named `d3d11.dll` files into one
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
Known APMITTL and APMIStableTextures requirements can be imported from the selected
engine's separately supplied `prerequisites/` package, with duplicate detection
and enable restoration. These optional author packages are not included in the
combined engine assembly; obtain them from their authors under their own terms.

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
AzurModManager.exe. Install `engines/combined/` from the build output as a whole;
do not copy an installed engine's MODs, cache, logs or Lua user state into it.
Windows supplies `d3dcompiler_47.dll`; the XXMI loader also requires the Microsoft
Visual C++ x64/OpenMP runtime (`VCOMP140.DLL`). Neither Microsoft DLL is bundled.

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
