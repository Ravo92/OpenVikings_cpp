# OpenVikings Remaster · Advanced README

[Player guide](Readme.md) · [Windows releases](https://github.com/Ravo92/OpenVikings_cpp/releases) · [Changelog](CHANGELOG.md)

## Find what you need

| I want to… | Go to |
| --- | --- |
| Set up a game | [Windows game files](#windows) · [Cultures 2 on Linux](#native-linux-build-for-cultures-2) · [Multiplayer](#multiplayer) |
| Build or debug | [Visual Studio](#build-from-source) · [Regression tests](#windows-regression-tests) · [Crash dumps](#debug-crash-dumps) · [Audio and video dependencies](#audio-and-video-dependencies) |
| Edit game data | [Savegame editor](#savegame-editor) · [Custom maps and campaigns](#custom-maps-and-campaigns) |
| Investigate a problem | [Diagnostic logs](#diagnostic-logs) · [Performance and verification](#performance-and-verification) · [Simulation and AI](#simulation-and-ai) |
| Profile the renderer | [Sprites and HUD](#sprites-and-hud) · [GPU timing](#gpu-timing) · [Terrain cache](#terrain-cache) |
| Help the project | [Contributing](#contributing) · [Credits](#credits) · [License](#license) · [Disclaimer](#disclaimer) |

## Project status

**In active development.** OpenVikings Remaster combines native Windows and Linux presentation with improvements to village life, transport, navigation, loading and audio. See the [changelog](CHANGELOG.md) for the latest updates.

The `remaster` branch is where improvements happen. The `reversed-game-authentic-behaviour` branch preserves the legacy reconstruction, including the original game's known defects.

Next steps include further bug fixes, performance improvements and support for larger settlements. Modernized multiplayer is included in `remaster` and remains experimental. Both Win32 (x86) and native x64 targets are maintained on `remaster`.

## What's new in the remaster?

- **Comfortable fullscreen:** DirectX 11 presentation, borderless fullscreen and mouse confinement, without repeatedly changing your desktop resolution.
- **An interface you can read:** Menus, HUD elements, the cursor and loading bar scale with your resolution.
- **Unicode text:** UTF-8 input and translations can use Windows font fallback for additional scripts. Coverage depends on installed fonts.
- **A clearer view:** Correct aspect ratios, a larger minimap with an improved frame, and smoother fullscreen videos.
- **Weather restored:** Rain, snow and sandstorms render in the 32-bit graphics path.
- **Better solo play:** AI takes over the other active human starting positions when you launch a multiplayer map in single-player mode.
- **Modern multiplayer:** Host or join games over your local network or by address, with player setup, civilization choices and automatic connection settings.
- **A modern runtime:** Current C++ and Windows services replace the reconstructed legacy runtime and private x87/compiler backends.
- **Updated rendering internals:** SSE2 handles packed sprite and terrain shading, replacing the old MMX paths.
- **Corrected sleep animations:** Viking wooden-spear soldiers lie down and get up at the intended pace when sleeping.
- **Natural stone colors:** The Viking stonemason's work animation shows rubble, stone blocks and marble in stone colors instead of metallic shades.
- **Livelier workshops:** Viking potters have an oven fire when making bricks, and bakers show their complete cake-baking animation.

## Getting started

### Windows

For the shortest setup instructions, see the [Windows player guide](Readme.md#start-playing-on-windows).

- Windows 10 version 1703 or later and a graphics device supporting DirectX 11.
- The [Microsoft Visual C++ v14 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170) for the architecture of the build you use.
- Your own legally obtained game and its original data. **8th Wonder of the World** is the main supported target; **Cultures 2** and **Die Saga** compatibility is experimental.
- A build of OpenVikings from the `remaster` branch. For **8th Wonder of the World**, download the Windows x64 or x86 ZIP under **Assets** on the [Releases page](https://github.com/Ravo92/OpenVikings_cpp/releases). You can also [build from source](#build-from-source).

Extract the ZIP and use `Game.exe` with your original installation as the working directory. For **8th Wonder of the World**, keep the following folders, filenames and language subfolders in the game-data root.

```text
datax/
  libs/       Original data archives (data0000.lib, ...)
  dm2/        Original SGT/DLS music data
  mouse/      Original .cur cursor files
  pictures/   Original pre/post .bmp images
  FMV/        Original films and language subfolders
```

The music backend is compiled into the engine; `gedx8musicdrv.dll` is no longer required. Win32 retains the reconstructed DirectMusic driver. The experimental x64 backend synthesizes the original SGT/DLS music through GothicKit/dmusic, without the legacy DirectMusic performance component. MPEG films use the Windows media components and available codecs; Cultures 2 BIK films use the integrated FFmpeg decoder. Run OpenVikings with the game-data root as its working directory; set this in your shortcut or Visual Studio debugger settings.

Each game has its own launcher, which selects its resource profile automatically. Use each game's own installation as its working directory. **Cultures 2** uses its own menus, campaign map, animal selection and music directory, supports compressed sound effects, and plays the original BIK videos through statically linked FFmpeg libraries, without `binkw32.dll`. **Die Saga** includes its own resource profile, the Nordland, Wunder and Saga campaign screens, and both user-campaign menus. Compatibility for both games remains experimental. **Northland** currently displays a notice that its data loading is not implemented yet.

Release packages share a version across x86 and x64. The release series starts at `1.5.1.0`. Each push to `remaster` increments the last number. After `1.5.1.999`, the next version is `1.5.2.0`. You can find the package version in the lower-left corner of the main menu, in the ZIP filename and in the Windows executable properties.

### Native Linux build for Cultures 2

The experimental Linux launcher uses the shared simulation, menus and music manager. SDL3 handles input, presents the software-rendered world and HUD, and plays sound effects, videos and synthesized music. Windows retains its Visual Studio projects and Direct3D 11 renderer.

Install a 64-bit Clang C++ compiler, a C compiler, CMake 3.20+, Ninja, patch, pkg-config, SDL3 3.2+, PangoCairo 1.50+ and FFmpeg development files (avcodec, avformat, avutil, swscale, swresample). Run from the repository root on x86-64 Linux.

```sh
CXX=clang++ cmake -S . -B build-linux -G Ninja
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
game="$PWD/build-linux/openvikings"
cd /path/to/Cultures2
"$game" set_language:4
```

Use the directory containing `DataX/Libs/data0001.lib` as the working directory. Language 4 selects Czech and 1 selects English. Keep the corresponding videos under `DataX/FMV/<language>`. Add `intro_skip` to skip the intro.

Drag with the middle mouse button to pan. Enable edge scrolling in the in-game GUI options or pass `gui_scroll_on_border:1` at launch.

For music, install the original `DataX/DM` folder including SGT scores, DLS banks and related files. CMake downloads a pinned dmusic revision and applies the same score fixes used on Windows. Set `-DOV_ENABLE_DMUSIC=OFF` for a build without that dependency. Linux currently omits Windows Waves reverb, CD audio and online multiplayer.

SDL chooses the sound output format on Linux. Sound options still let you adjust effects volume and turn jingles on or off. Linux uses a 60 FPS cap only when VSync is on and the driver cannot provide it.

To exercise the game with your own files, add these configure options, adjusting paths and language as needed.

```sh
-DOV_CULTURES2_DIR=/path/to/Cultures2 -DOV_GAME_LANGUAGE=4 \
-DOV_GAME_ARCHIVE=/path/to/Cultures2/DataX/Libs/data0001.lib \
-DOV_MUSIC_DIRECTORY=/path/to/Cultures2/DataX/DM \
-DOV_GAME_VIDEO=/path/to/Cultures2/DataX/FMV/Cze/intro_00.bik
```

## Multiplayer

Experimental multiplayer replaces DirectPlay with a native Windows TCP/IP connection. Use the same OpenVikings build and game profile on every computer; original Cultures executables use a different protocol.

Host or join through the multiplayer menu. Leave the search address empty for IPv4 LAN discovery, or enter a hostname, IPv4 address or IPv6 address for direct discovery. Allow **TCP and UDP port 25840** on the host. Up to ten players share a session; losing the host ends it. Map and save transfers verify their size and checksum before replacing local files.

This implementation targets trusted LANs and private VPNs. Public matchmaking, relay services, automatic NAT traversal, encrypted transport and host migration are outside this version.

## Build from source

1. Check out `remaster`, which includes both Win32 and native x64 targets.
2. Open `OpenVikings.slnx` in Visual Studio with the C++ desktop development tools, **MSVC v145**, a Windows SDK and the **vcpkg package manager** component installed. A separate vcpkg checkout can instead be selected through `VCPKG_ROOT`.
3. Select **x86 (Win32)** or **x64**, and **Debug** or **Release**. Native x64 runtime validation remains in progress.
4. Right-click the desired game project and choose **Set as Startup Project**. Under **Properties > Debugging > Working Directory**, select that game's data root.
5. Build the game project; its shared engine dependency builds automatically. The first build restores pinned FFmpeg and, for x64, GothicKit/dmusic packages through vcpkg and requires internet access. Outputs are written below `OpenVikings/<project>/<architecture>/`. Choose `x86` or `x64`; Debug and Release executables share the same directory, with a lowercase `d` suffix identifying Debug.

| Startup project | Release executable | Debug executable | Status |
| --- | --- | --- | --- |
| `OpenVikingsEightWonders` | `Game.exe` | `Gamed.exe` | Main supported target |
| `OpenVikingsCultures2` | `Cultures2.exe` | `Cultures2d.exe` | Experimental resource compatibility |
| `OpenVikingsDieSaga` | `OpenVikingsDieSaga.exe` | `OpenVikingsDieSagad.exe` | Experimental resource compatibility |
| `OpenVikingsNorthland` | `Game.exe` | `Gamed.exe` | Launcher prepared; game loading pending |

For example, the x64 EightWonders executables are `OpenVikings/OpenVikingsEightWonders/x64/Game.exe` and `Gamed.exe`. Each project's `symbols/` directory contains matching, separately named PDB files; intermediate files remain isolated in `obj/Debug/` and `obj/Release/`. The remaster asset pack and license notices are copied beside the executables. Game selection requires no command-line argument.

`OpenVikingsEngine` is the common static library, maintained in `OpenVikings.vcxproj`. Its Release/Debug libraries are `OpenVikings/OpenVikingsEngine/<architecture>/OpenVikingsEngine.lib` and `OpenVikingsEngined.lib`. They are linked into the game executables and cannot be started by themselves. Shared build settings are in `OpenVikings.Build.props`.

Parallel C++ compilation (`/MP`) is enabled for all configurations, so source files in the shared engine can compile concurrently. Visual Studio's C/C++ maximum concurrent compilation setting controls the process limit. Build logs stay with each configuration's intermediate files, for example `OpenVikings/OpenVikingsEightWonders/x64/obj/Debug/OpenVikingsEightWonders.log`. Reload the solution after changing shared build settings if Visual Studio still uses an older output or log path.

The project uses **C++17**. Install the Visual C++ runtime matching the architecture and configuration of your executable. Debug executables additionally need the MSVC Debug runtime installed with Visual Studio.

### Optional Steamworks support for 8th Wonder

The Windows launcher can use Valve's [Steamworks SDK](https://partner.steamgames.com/doc/sdk) redistributable for an owned copy of **Cultures - 8th Wonder of the World** (App ID 351870). The SDK is optional. No Valve files are included.

1. Create a local `Steamworks` folder next to `OpenVikings.slnx`. Place `steam_api64.dll` (x64) or `steam_api.dll` (Win32) there. You can keep both files in the same folder. Use a runtime with `SteamAPI_InitFlat` and SteamUtils v010 or v011. Git ignores this folder. Each EightWonders build copies the matching DLL beside the executable.
2. Keep a backup of the original executable. For a Steam launch, put the remaster `Game.exe` and the matching DLL in the installed game directory. Start the game from Steam. Double-clicking the installed `Game.exe` without arguments also requests a Steam launch. The request is limited to the standard `steamapps/common/Cultures 8th Wonder` installation with its app manifest.
3. For diagnostics, add `-log:renderer` in Steam's launch options. Look for `steam_start` and `steam_overlay` in the latest file under `logs/Renderer`. A ready session identifies the app. Overlay availability may change a few seconds later. The separate `frame_profile_status` overlay field refers to the game's own graphics display.

If the matching local DLL is absent, the build uses `STEAMWORKS_SDK` when set. Point it to the SDK folder containing `redistributable_bin` before opening Visual Studio. With neither source configured, the build skips the copy.

Use `-nosteam` to skip this integration. Missing or incompatible DLLs and failed initialization leave the standalone game available. Starting from a debugger, a separate build directory or with arguments never redirects to the installed executable. For local SDK debugging only, Valve supports a `steam_appid.txt` file containing just `351870` in the working directory. Remove it before using the normal Steam launch path. Never distribute it.

### Windows regression tests

From a Visual Studio Developer Command Prompt, run the tests from the repository root. They build against the same engine as the launchers. The display test opens a small Direct3D 11 window. The tests generate their own inputs and require no game installation.

```bat
msbuild tests\Windows.vcxproj /t:Test /p:Platform=x64 /p:Configuration=Release
msbuild tests\Windows.vcxproj /t:Test /p:Platform=Win32 /p:Configuration=Release
```

To run one test, replace `/t:Test` with `/t:RunTest /p:TestName=WindowsDisplay` and use the desired test's filename without the `.cpp` extension.

To include the campaign test, add `/p:OV_CULTURES2_DIR="C:\Games\Cultures2" /p:OV_GAME_LANGUAGE=4` for Czech, or use the language ID for your copy. The test runs in the selected directory, opens a campaign map, resizes the window and returns to the main menu.

### Debug crash dumps

Start the Debug executable directly to record crashes without Visual Studio. A hidden diagnostic instance of the same executable monitors it and writes a full-memory `.dmp` plus a `.txt` error report into the game's startup working directory. Dumps cover unhandled exceptions, explicit fatal game errors, CRT assertions, `abort()`/`terminate()` and unhandled fail-fast exceptions. The diagnostic instance exits when the game ends; starting under Visual Studio keeps the existing debugger in control.

Keep the matching executable and PDB from `symbols/` with the dump when investigating or reporting a crash. Full-memory dumps can be several hundred megabytes. Release builds do not start the diagnostic instance or generate these dumps. The working directory must be writable.

### Audio and video dependencies

FFmpeg is linked statically for both Win32 and x64, using the dynamic Visual C++ runtime. The checked-in `vcpkg.json` and local overlay in `tools/vcpkg/ports/ffmpeg/` restrict the package to Bink video/audio, the Bink demuxer, local file access and image/audio conversion. Unrelated codecs, encoders, muxers, network protocols, hardware video backends and command-line tools are disabled; no separate FFmpeg executable or Bink DLL is needed at runtime. Dependency files stay in the ignored `vcpkg_installed/Win32/` and `vcpkg_installed/x64/` folders. Each architecture has its own manifest installation, so switching platforms retains both sets of headers and libraries. Missing FFmpeg files invalidate the restore stamp automatically. On the next build, vcpkg automatically replaces the earlier broad FFmpeg package with this smaller configuration; the resulting executable size has not yet been measured. Built executables receive FFmpeg's license text and [third-party notices](THIRD_PARTY_NOTICES.txt) in their `licenses/` folder. Playback through the new backend still needs an in-game check after rebuilding.

The x64 music package is also linked statically and restored automatically. Its local overlay adds the embedded pattern tracks used by Cultures, sequence tracks and native lifetime corrections. Music still needs its original loose music directory; General MIDI instruments use the installed Windows `drivers/gm.dls` when absent from that directory. The native synthesizer does not reproduce every DirectMusic effect, and listening/transition checks remain pending. Package details are in [the music overlay](tools/vcpkg/ports/dmusic/README.md); its license is copied to `licenses/DirectMusic.txt`.

## Savegame editor

Open [SavegameEditor.cmd](tools/savegame_editor/SavegameEditor.cmd) to edit a Windows Cultures `.sav` file with the standalone desktop editor. It requires **Python 3.10 or newer with Tkinter** and no third-party packages. You can also run `python tools/savegame_editor/editor.py` or pass a save filename on the command line.

- Edit villager names, needs, hitpoints, equipment condition and experience values.
- Edit stored goods in completed buildings, using your game data to identify the correct stock slots.
- Change save descriptions, map display names and slot IDs; inspect file blocks or export a JSON overview.
- Export a new map folder with **map.dat**, **map.ini**, existing buildings, villagers, animals, vehicles and signposts. Companion text files preserve villager names.
- Undo and redo edits, then save a new copy. The editor preserves untouched data and refuses to overwrite the source or an existing file.

Choose **Game data...** and select your game installation for building, good, job and experience names. When opening a save inside an installation containing `DataX/libs`, the editor finds it automatically. Names come from the game's internal definitions. **Export map...** requires matching game data and a new output folder. It creates a new starting map; mission definitions/progress, scripted AI and exact runtime state are not exported. Terrain editing, object creation in saves, job changes and linked mission editing remain outside the editor's scope.

### Custom maps and campaigns

Folder-based maps belong under `data/maps/<map-name>/`, including the generated `text` subfolder. The `UserMaps` folder continues to expect `.c2m` archives.

**Die Saga** additionally reads user campaigns from `datax/usercampaigns/campaign00/` and `campaign01/`. Archives (`*.c2m`) are handled as in the original game. Unpacked campaigns are also accepted, either as `<map-name>/currentusermap/map.ini` — the layout produced by extracting an archive, whose `currentusermap` folder is the package root — or as `<map-name>/map.ini` without that extra level. Only the map folders directly inside the campaign directory are considered, so keep backups and language trees outside them or out of the scan's reach. This loose-folder support is a remaster addition; the original game reads archives only. Maps with the same GUID share one list entry; when both forms are present, the unpacked folder takes precedence over the archive.

## Diagnostic logs

Logging is **off by default**. Without a logging option, the game creates no log directory or files. Enable the categories needed for an investigation in a shortcut's target or Visual Studio's **Debugging → Command Arguments**:

| Option | File in the game root |
| --- | --- |
| `-log:network` | `logs/Network/<timestamp>.log` |
| `-log:ai` | `logs/AI/<timestamp>.jsonl` |
| `-log:renderer` | `logs/Renderer/<timestamp>.log` |

Options can be combined, for example `-log:network -log:ai -log:renderer`. Logs are grouped by topic. Each filename uses the local start time in `YYYYMMDD_HHMMSS` format, for example `logs/Renderer/20261123_153045.log`. Files from the same run share the same timestamp. Set Visual Studio's **Working Directory** to the game root, which contains the original game data.

AI logs record building plans and refusals, material requests, production, worker searches and assignments, family planning, recruitment, attack waves and failed routes. Snapshots include inventories, construction progress, workplaces, inhabitants, targets and pending commands. The renderer log records graphics initialization and errors, display/texture changes and periodic frame-rate summaries. Network logging records the existing protocol diagnostics.

All categories share a background writer and an ordered queue. Accepted records are retained until written; normal shutdown stops the producers, drains the queue, flushes the files and joins the writer. Identical AI observations may be summarized with a repetition count; remaining summaries are saved at shutdown too. Logging does not change AI rules, savegames or synchronization. A sampled `no_progress_ticks` value is a diagnostic clue; resting and waiting can also be normal.

When reporting a problem, include the savegame, revision and relevant category log. The earlier `ai_log` and `multiplayer_log` options are replaced by the category switches above.

### Performance and verification

Open PowerShell in the original game folder. The examples assume the remaster executable is in that folder. If you followed the shortcut setup, replace `.\Game.exe` with the path to the extracted executable, for example `& "C:\Games\OpenVikings\Game.exe"`. Use the same map, resolution, zoom and camera route for both runs.

**Performance with the statistics panel**

```powershell
.\Game.exe -log:renderer -gfx_frame_profile:1 -gfx_render_info:1 -gfx_vsync:0
```

**Pixel verification**

```powershell
.\Game.exe -log:renderer -gfx_renderer_verify:1 -gfx_vsync:0
```

Verify replays drawing commands to check the output. Use the performance run for frame times.

VSync is on by default. Change it in **Options > Graphics** while playing, or start with `-gfx_vsync:0` to turn it off from the main menu onward. The game saves changes made in the graphics menu.

On Windows, use `-gfx_render_info:1` to show render statistics in the upper-right corner. The panel updates four times per second and shows FPS, the latest frame time and the average and peak frame times for the sample. It also shows the actual world and HUD rendering paths, render and output dimensions, VSync and verification status. It works independently of `-log:renderer`.

Use `-log:renderer -gfx_frame_profile:1` to record CPU-side timings between presented frames. Check for `enabled=1` in `frame_profile_status` and `frame_profile` entries in the renderer log. The on-screen panel alone does not enable profiling.

For foreground benchmarks, keep frames with `window_active=1 app_active=1 focus_event=0` and zero `inactive_wait_ms`. A frame can include a background wait before the window regains focus. On Windows, `focus_ms` measures focus and activation callbacks separately from the remaining message and input processing in `messages_ms`.

From renderer revision 39 onward, add `foreground_ms`, `landscape_background_ms` and `landscape_foreground_ms` to compare foreground time with earlier logs. The landscape passes reuse projected positions and landscape visibility decisions within one frame. A separate `-log:renderer -gfx_renderer_verify:1` run recomputes these decisions and reports any `landscape_cache_mismatch` alongside the existing pixel verification.

### Sprites and HUD

The `sprite_optimization_summary` entries break down input uploads, palette reuse, matrix trimming and replay storage savings. Compare `gpu_bins` and `direct_columns` with the indexed kernels in `sprite_gpu_timing_summary`. For comparisons with earlier CPU timings, add `schedule_ms` and `tile_lists_ms` to `build_ms` in `sprite_host_phase_summary`.

For sprite spans above 32 draws, `coarse_bins` filters ordered 64×64 candidate lists into 16×16 GPU tiles. The shader handles successive groups of 256 candidates in order. The indexed path remains available if shader creation fails. `sprite_optimization_summary` reports these spans in `coarse_spans` and `coarse_commands` separately from `gpu_assigned_commands`. The `gui_snapshot_*` counters track reuse of unchanged HUD images and tiles.

Revision 41 reports `gui_snapshot_ms` separately within `gui_ms`. Add it to `gui_desktop_ms` when comparing desktop work with revision 40. True-color GUI backgrounds reuse the snapshot for their load generation. Verify rechecks pixels and reports `gui_generation_checks` and `gui_generation_mismatches`. Mutable and indexed images retain pixel checks.

On Windows, add `-gfx_sprite_bins:2` to a profiling run to alternate between 31-frame blocks of GPU filtering (`sprite_bins=1`, default) and indexed lists (`sprite_bins=0`). Use `-gfx_sprite_bins:0` for a dedicated indexed run. Compare `coarse_bins` with `indexed_large` per target in `sprite_gpu_timing_summary`. Both sample all spans above 32 draws every 16th frame. Check commands and `dirty_pixels` per sample for similar workloads before comparing `avg_ms` or `ns_per_command`.

Revision 42 combines adjacent matrix passes and intervening sprite draws on the GPU. Each group owns four columns and uses 16 KiB of shared memory for up to 1024 destination rows. Larger regions and devices without the shader keep the separate GPU passes. Use `-gfx_matrix_fusion:2 -gfx_sprite_bins:1` for a comparison in alternating 37-frame blocks, `-gfx_matrix_fusion:1` for normal rendering and pixel verification, or `-gfx_matrix_fusion:0` for the previous path. Compare frames with similar matrix activity. The `matrix_fusion` field identifies the selected path. The `fused_dispatches` and `saved_dispatches` fields show actual use and the reduction in GPU launches. GPU samples appear under `fused_columns`.

### Simulation and AI

Revision 40 keeps `game_logic_ms` and `gui_ms` as totals. The `tick_*_ms` values break down simulation work for the `game_ticks` executed during the frame. The `gui_input_ms`, `gui_desktop_ms` and `gui_labels_ms` values are included in GUI time. Count these details only once. Use `computed_projections`, `reused_projections` and `skipped_projections` to compare the two landscape passes during normal rendering.

Within `tick_moveables_ms`, use `tick_human_ms`, `tick_animal_ms` and `tick_vehicle_ms` for totals by type. The remaining time includes array scans and removals. The cross-type totals `tick_path_ms` (next-direction searches) and `tick_ai_ms` (conditions, movement callbacks and AI updates) are already included in the type totals.

For frames with human updates, match `human_ai_profile` to `frame_profile` by frame number. The timings and call counts cover conditions, movement callbacks, task execution, task machine checks and individual transitions. Revision 43 keeps `movement_ms` inclusive for comparisons. Its components are `exploration_ms`, `animal_claim_ms` and `movement_other_ms`. The scout subset appears in `scout_exploration_ms` alongside `scout_calls` and `scout_radius_max`. Other timings and the peak exclude nested AI scopes. The longest single call has its phase, duration and input values recorded, including the human, job, task and step IDs. The detail is included in `tick_ai_ms`.

### GPU timing

The Windows profiler polls GPU completion events for the previous and current frame around Present. The `gpu_prev_*` and `gpu_current_*` fields use 1 for complete, 0 for pending and -1 for unavailable. Pending work may still be buffered by the driver. A change during Present shows overlapping GPU progress and cannot establish the cause of a stall on its own. `present_probe_ms` measures polling and marker overhead separately from `present_ms`. The `gpu_pending_*` counts and `gpu_oldest_*_ms` ages cover earlier frames only. DXGI reports the last submitted present ID in `dxgi_present` and the most recently displayed IDs in `dxgi_displayed_*` when available. A value of -1 indicates unavailable data. With tearing enabled, a gap between IDs can include skipped frames.

To investigate slow presents, match `gpu_oldest_frame_before` and `gpu_oldest_frame_after` to the earlier `frame_profile` records. Zero means no identified earlier frame. On Windows, `terrain_gpu_profile` records a GPU timestamp interval per terrain pass, its dispatch count and asset uploads. Group by `frame` for the originating frame. The profiler polls without flushing and reports the result at `observed_frame`. A negative `gpu_ms` indicates an invalid interval. The GPU interval covers dispatches and excludes earlier asset preparation.

### Terrain cache

Revision 47 prepares terrain, lighting and road and house overlays while the loading screen is visible. The cache uses 1024-pixel pages. Small overlay edits redraw only the changed area and preserve the surrounding ground. Scrolling samples the same world coordinates across ring-buffer splits.

- In `terrain_cache_warmup`, check `stage` for the menu, a menu map rotation or a game load. `mode=complete` means all layers fit. With less memory, `base` prepares only the ground and `demand` defers page creation. `cpu_ms` includes the final `checkpoint_ms` wait and any Verify replay.
- In `terrain_cache_profile`, check `first_draw=1` for work left after loading. Compare `hits` with `copies`, and track `source_reloads` and `evictions`. `cache_bytes` counts one image per allocated layer and the shared work bitmap, excluding driver and checkpoint overhead.
- Match `terrain_update_profile` and `terrain_overlay_patch` by frame. Compare `patch_pixels` (published area), `patch_target_pixels` (including guard pixels) and `patch_page_pixels` (equivalent full targets). `patch_cpu_ms` is part of `overlay_cpu_ms`. `overlay_pages` counts full overlay redraws. `patch_fallbacks` counts changes that needed a full page.
- Group `terrain_gpu_profile` by `layer`. Loading passes use `load_base`, `load_lighting` and `load_overlays`. Local edits use `overlay_patch`. For isolation, `-gfx_terrain_map_cache:0` disables the page cache and `-gfx_terrain_single_dispatch:1` disables grouping. The existing `-gfx_terrain_full_redraw:1` also bypasses the page cache.

With Verify enabled, `terrain_patch_compare` checks the entire updated page against an independent redraw, including pixels outside the changed area. `terrain_region_compare` checks the complete static image on full and regional updates. `terrain_scroll_compare` checks exposed strips with the same world-space context. Look for actual reuse, nonzero patch counts after construction and zero `mismatched_pixels`. For full-image differences, match `terrain_region_difference` by `comparison` to inspect the first pixel, colors and bounds.

For a terrain-input comparison, use the same save, camera route, resolution and zoom sequence in both runs. On Windows, add `-gfx_terrain_cpu_rows:1` to compare CPU terrain rasterization with the default GPU path. Combine it with `-gfx_terrain_immutable_inputs:1` for the older baseline with per-pass buffers. Run pixel verification separately with `-log:renderer -gfx_renderer_verify:1`.

### Troubleshooting chest animations

For a chest that still looks closed after giving its reward, start with `-log:renderer` before opening it. The log adds `chest_open_actor`, `chest_open_begin`, `chest_open_end` and `chest_draw` events with map coordinates, logical state, expected/actual graphics, configured frames and static-cache state. Draw observations follow the most recently opened chest and record changes per display and render pass. Reproduce the appearance, leave the chest visible briefly, then exit normally and include that run's file from `logs/Renderer/` with the report. A submitted draw call does not by itself confirm visible pixels.

## Contributing

Bug reports, code improvements and help checking the game are welcome.

For a useful bug report, include the revision you played, the map or savegame, steps to reproduce the issue and what you expected to happen. Screenshots help with visual problems. If you can compare the behavior with the original game, include what you found.

Keep pull requests focused and explain what changes for players. Preserve both Windows targets and the Linux build. Use the original Windows behavior as the reference and identify intentional remaster changes. Please do not upload original game assets.

Keep game rules and resource lifetimes in the shared engine. For example, `DSManager.cpp` manages sound slots and fades. `SoundBackend.h` defines the operations that `DSManagerWin32.cpp` and `DSManagerSDL.cpp` implement. Rendering interfaces live in `src/render/` and desktop services in `src/platform/`.

Register shared engine files in `cmake/Engine.cmake` and `OpenVikings.vcxproj` with its `.filters` file. Linux adapters live in `cmake/Linux.cmake`, with optional score playback in `cmake/DirectMusic.cmake`. Register portable tests in both `cmake/Tests.cmake` and the `Check` list in `tests/Windows.vcxproj`. Gate tests that need game data on the corresponding configure option.

Format C++ changes with `python tools/format_sources.py` using clang-format 22; use `--check` to verify formatting. Use tabs, braces on their own lines, braces for every `for` loop and every branch of an `if`/`else` chain, and one statement per line. Keep function argument lists on one line, a blank line above each function's final return, and no trailing empty lines in source files.

[Join the CulturesNation Discord](https://discord.gg/S3JTYnF) to discuss the games and the project.

## Credits

Cultures was created by **Funatics Software**. OpenVikings is a community project built out of appreciation for these games.

Related projects include the [Open Northland](https://github.com/s-nems/open-northland) and [Cultures Saga Patches](https://github.com/Basssiiie/cultures-saga-patches), whose community fixes help inform our bug investigations.

## License

The source code is licensed under the [GNU General Public License v3.0](LICENSE). This license does not cover the original game's proprietary assets.

## Disclaimer

OpenVikings is an independent, unofficial fan project developed through reverse engineering for education, research and personal enjoyment. It is not affiliated with, endorsed by or supported by Funatics Software or Daedalic Entertainment.

The original game, its trademarks and its copyrighted content remain the property of their respective rights holders. The original game's data files are not distributed with this engine replacement. You must provide your own legally obtained game data; this project grants no rights to those assets and does not endorse copyright infringement.

Rights holders with concerns about this project are welcome to [contact the maintainer](https://github.com/Ravo92).
