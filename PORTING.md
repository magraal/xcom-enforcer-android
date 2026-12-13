# new-repo

Port of the XCOM Enforcer engine.

## Goal

Make XCOM Enforcer (2001, Unreal Engine 1) run on modern systems. Two possible
paths:

1. Port XCOM Enforcer to a modern engine fork of Unreal Engine 1.
2. Reuse the game data with a compatible Unreal Engine 1 runtime.

## Status

The SurrealEngine source is in this repository (a copy of upstream `master`, no git
history from upstream). X-COM: Enforcer now starts on Linux with the GOG data: the
launcher finds the game, the intro map plays and the main menu shows. Two parts are
open: the menu does not answer mouse clicks yet, and the Android build is still a
status page only (see `android/README.md`). The pick and its reasons are in
"Engine choice" below.

### What was added

- `SurrealEngine/UE1GameDatabase.h` — new value `KnownUE1Games::XCOM_ENFORCER_420`, the
  SHA1 sum of the GOG `System/XCom.exe`, and `XCom.exe` / `Enforcer.exe` in the list of
  executable names the engine looks for.
- `SurrealEngine/UE1GameDatabase.cpp` — `FindUE1GameInPath` matches the GOG executable by
  SHA1. Other Enforcer builds fall back to the file name.
- `SurrealEngine/GameFolder.cpp` — the game shows as "X-COM: Enforcer", version 420.
- `SurrealEngine/GameFolder.h` — new helper `GameLaunchInfo::IsXComEnforcer()`.
- `SurrealEngine/Packages/Core/UObject.cpp` — after a struct property is loaded, the
  stream moves to the end of the size in the property header. Enforcer structs are
  saved with more bytes than the engine's own struct layout reads, and without this the
  package reader loses track and stops with "Unexpected end of file in XMenu".
- `SurrealEngine/Packages/Core/UStruct.cpp`, `Package/ObjectStream.h` — extra messages
  when a package fails to load. Set `DUMPPKG=1` to dump the name and export tables, or
  `DUMPPROPS=1` to dump property loading.
- `tools/run-enforcer-linux.sh` — starts the built engine with a game folder.
- `tools/inspect_gamefolder.py` — reads a legal GOG or retail install and prints the
  folder layout, the SHA1 sums of the executables and the package list. Use it to fill
  `SHA1Database` and to replace the name-only detection.
- `android/` — Gradle and CMake project for an arm64 APK. It builds an APK with a
  native library that reports the port status. No game code, no SDL2 yet.

### What was checked

- A full Release build on Ubuntu 24.04 with GCC makes `SurrealEngine`,
  `SurrealEditor` and `SurrealDebugger`.
- The launcher found the GOG install of X-COM: Enforcer, version 420.
- The game loaded `Core.u`, `Engine.u`, `XMenu.u` and `Enforcer.u`, played the intro
  map `NewEntry.xcm` and showed the main menu with Single Player, Multiplayer, Options
  and Quit. ESC opens the menu from the intro map.
- The game was started on a virtual X server with software OpenGL (Mesa llvmpipe) and
  the OpenAL null device. On a normal desktop, system OpenGL and OpenAL are enough.
- Mouse input works. The game's menu was driven by relative mouse movement only, and
  the X11 window dropped pointer events that named another X window. The fixes:
  `SurrealWidgets/src/window/x11/x11_display_window.cpp` translates the pointer from
  root coordinates instead of dropping the event, and sends the relative movement too;
  `SurrealEngine/Engine.cpp` unlocks the cursor whenever the game asks for a visible
  mouse; `URootWindow.cpp` follows the absolute pointer position. Tested: the main menu
  answers clicks, Single Player, the profile list, typing a name and the Start arrow all
  work.
- The first mission plays. `Map00` opens, the player logs in and the third-person
  camera, HUD, health, ammo and the Laser Rifle are drawn. The arrow keys move the
  player. Missing natives are logged by name (`VM/Frame.cpp`) instead of failing as an
  unknown error.
- `Native/NEnforcerPlayer.cpp` adds the five natives of `EnforcerPlayer`:
  `CalcEnforcerView`, `SetupEnhancements`, `GetZone`, `GetItemUpgradeCost` and
  `SetActorFreeze`. `CalcEnforcerView` puts the camera behind the player at the wanted
  distance and traces back from the player so the camera does not go through walls.
  `SetupEnhancements`, `SetActorFreeze` and `GetItemUpgradeCost` are stubs; `GetZone`
  returns none, which logs an "Accessed None" line but does not stop the game.
- The level start twice threw "Array is not a variable" and dropped to the error
  window. The cause is in `VM/Iterator.cpp`: `AllActors` cleared its output actor when
  it reached the end of the actor list. X-COM: Enforcer reads the player it found after
  the loop. The original engine 1 iterator leaves the last match in place, and the engine
  now does the same.
- OpenGL with software Mesa (llvmpipe) crashes in `UnmapVertices` when antialiasing is
  set to `Off`. `MSAA4x` works.
- The test runs the game in a 640x480 window. A larger window is not checked.
- `android/`: `gradle assembleDebug` with JDK 17, SDK 35, build-tools 35 and NDK
  27.2.12479018 made `app-debug.apk` (405 KB). `aapt2 dump badging` shows package
  `org.surrealengine.xcomenforcer`, minSdk 24, launch activity `MainActivity`, and the
  APK holds `lib/arm64-v8a/libsurrealengine_android.so`. It was not installed on a
  device, so the screen was not seen.
- `android/`: a CMake configure of the engine sources with the NDK toolchain stops
  with `Could NOT find OpenGL` in `SurrealWidgets/CMakeLists.txt:22`. Android has EGL
  and OpenGL ES, not desktop GL, so the widget layer needs a new path.

### Try it

1. Build the engine (see `Docs/Building.md`).
2. Start `tools/run-enforcer-linux.sh "/path/to/X-COM Enforcer"`, or start
   `SurrealEngine` and add the game folder (the one that holds `System/XCom.exe`) in
   the Folders tab.
3. The Games tab lists "X-COM: Enforcer", version 420. Press Play.
4. The intro map plays. Press ESC to open the main menu.

The first mission now plays. Later missions, enemies, the cutscenes and the player
enhancements are not checked yet.

## What the game uses

- XCOM Enforcer runs on Unreal Tournament build 420 (Unreal Engine 1).
- It ships its own game packages and its own editor (X-ComEd, UnrealEd 2.0).
- It uses the Wheel of Time particle system, which is native C++ code.
- It has the UT multiplayer code (mutators and more), so the engine must be UT-based.

## Engine choice

**Pick: fork [SurrealEngine](https://github.com/dpjudas/SurrealEngine) (dpjudas), the same
way [DXEngine](https://github.com/JuggyMcNutty/DXEngine) forked it for Deus Ex.**

### Reasons

1. **You can change it.** SurrealEngine is open source (zlib license). Epic's Unreal
   Engine 1 source is not open, so a fork of the real engine cannot be shared or built
   from a public repo.
2. **It is a full rewrite in C++.** SurrealEngine reimplements the engine, so there is
   no Epic source license to obey. DXEngine shows that this works: it plays Deus Ex,
   a game that also uses a UT-based build.
3. **Modern graphics and systems are already there.** It uses Vulkan, Direct3D 11,
   OpenGL 3.2 and Metal, and runs 64-bit on Windows, Linux and macOS.
4. **It knows the neighbor games.** It already detects other UE1 games, including
   Wheel of Time (build 333) and Clive Barker's Undying (build 420). That code is a good
   base for Enforcer's particle system and for its build 420 packages.
5. **Small, clear code base.** One C++ project with CMake. A new game entry is a
   small change, not a new engine build.

### Known costs and risks

- **No networking.** SurrealEngine has no network code at all, so Enforcer multiplayer
  is not possible at first.
- **Native game code must be rewritten.** Enforcer's native particle system has no
  source, so it must be rewritten in C++ inside the fork.
- **Native mods never work.** SurrealEngine rejects native (C++) mods by design.
- **Packages are not detected yet.** The engine detects UT 436 and 469, not UT build
  420 game data. Enforcer needs its own detection entry first.
- **Some engine features are still missing** (movers, portals, AI, saving in some
  cases). See [Status.md](https://github.com/dpjudas/SurrealEngine/blob/master/Docs/Status.md).
- **Upstream rule:** SurrealEngine asks that contributions are not made mainly with AI
  tools. A hard fork (like DXEngine) avoids this, but it also means no merges from
  upstream.

### Options that were not picked

- **OldUnreal UT99 469 patches** — the best UE1 engine for UT99: 64-bit, XOpenGL,
  OpenAL, Windows/Linux/macOS. But the repo publishes patch builds and notes, not the
  engine C++ source, and the source stays under Epic's license. You cannot rebuild it
  to load Enforcer, and you cannot share a fork. Good as a reference for engine
  behavior.
- **fgsfdsfgs/UE1** — Unreal v200 source made to build with GCC and SDL2 on Windows,
  Linux, ARM and PSVita. It is an Unreal base, not a UT base, so it lacks the UT
  features Enforcer uses, and it also builds from non-public engine source.

## The GOG version

What is known about the GOG release, from a real install:

- The main program is `System/XCom.exe`, not `Enforcer.exe`. GOG SHA1 sum:
  `8279daf97b72c9dde5dd85e41bf9e82280c594c1`. `Enforcer.dll` holds the game code.
- The engine build is Unreal Tournament 420. Packages have version 69. `System` holds
  `Core.u`, `Engine.u`, `XMenu.u`, `XDecoration.u`, `XInventory.u`, `XPawn.u`,
  `Enforcer.u`, `UWindow.u`, `ParticleSystems.u` and the `*.int` config files.
- Maps use the `.xcm` extension, in the `Maps` folder. The intro map is `NewEntry.xcm`.
  Save games use `.usa`. Textures (`.utx`) are in `Textures`, sounds (`.uax`) in
  `Sounds`, music in `Music`, movies in `Movies`.
- The install is about 470 MB and 217 files. A GOG install of the whole folder is
  enough: no installer step is needed.
- The game uses `XMenu.u` for the main menu. Enforcer saves some struct values with
  more bytes than the class layout shows, so the package reader needs the resync that
  `UObject.cpp` now does.
- The box and the GOG bundle include the game editor. Sources name it XCOMed; it is
  UnrealEd 2.0 with a new splash screen.

## Android APK

The APK is in `android/`. Build steps are in `android/README.md`.

State: the APK builds and holds a native library, but the library does not start
the game. The engine sources do not compile for Android yet. Work left:

1. Window and input: build SDL2 for Android and use the existing SDL2 display backend.
2. Render path: add OpenGL ES, or use the Vulkan device on Android.
3. Audio: build `Thirdparty/openal-soft` for Android.
4. Game data: load the user's GOG data from app storage. Keep it out of the APK.
5. Entry point: a JNI function that runs `GameApp` on a background thread.

## Plan

- [x] Get the game data and list the packages and the engine build.
- [x] Fork SurrealEngine and add a detection entry for the Enforcer data.
  (The SHA1 sums of the known `Enforcer.exe` builds are still needed.)
- [x] Add an Android APK build path. (Build only; the game does not start yet.)
- [ ] Compile the engine core for Android (window, render, audio).
- [ ] Load the menu map, then the first level.
- [ ] Port the missing native functions the game logs.
- [ ] Rewrite the Wheel of Time particle system in C++.
- [ ] Check display scaling, input, audio and save/load.

## Notes

- XCOM Enforcer uses Unreal Engine 1 packages (`.u`, `.utx`, `.uax`, `.umx`, `.unr`).
- Enforcer game data is copyrighted. Keep it out of the repo and ask the user for a
  legal copy at run time.

## License

No license yet. Add one before you share code or game data. A fork of SurrealEngine
must also keep its zlib license.
