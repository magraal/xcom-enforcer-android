# X-COM: Enforcer for Android

This repository is a fork of [SurrealEngine](https://github.com/dpjudas/SurrealEngine)
that makes X-COM: Enforcer (2001, Unreal Engine 1, build 420) run on a new engine.
It adds the Android app and a GitHub Actions build that makes an APK.

## State

The engine runs the game on Linux. The first mission, `Map00`, loads and plays:
third-person camera, HUD, health, ammo and the Laser Rifle are drawn, and the
arrow keys move the player.

The Android APK now holds the real engine. It builds the whole engine for
arm64 with SDL2, Vulkan and OpenAL Soft, and starts the first mission. It was
built here, but it was not started on a phone or an emulator yet.

| Part | Linux | Android |
| --- | --- | --- |
| Engine core and game code | works | builds |
| First mission | plays | starts on launch (not tested on a device) |
| Window and input | X11 | SDL2, tap is a mouse click |
| Renderer | OpenGL 3.2 | Vulkan |
| Audio | OpenAL | OpenAL Soft |
| Game data | from the game folder | from the app folder, copied by hand |

See [android/README.md](android/README.md) for the install steps and the known
gaps. The menu needs a keyboard, so the app starts `Map00` directly.

## Get the APK

1. Open the **Actions** tab.
2. Pick the newest **Android APK** run.
3. Download the artifact named **xcom-enforcer-debug-apk**.
4. Unpack the zip and install `app-debug.apk` on an arm64 device.

The APK is a debug build. It is not signed for the Play Store.

## Build it yourself

You need JDK 17, Android SDK platform 35, build-tools 35, NDK 27.2.12479018 and
CMake 3.22.1.

```
cd android
echo "sdk.dir=/path/to/Android/Sdk" > local.properties
./gradlew assembleDebug
```

The APK is at `android/app/build/outputs/apk/debug/app-debug.apk`.

The workflow runs the same command (`./gradlew assembleDebug`) with the same SDK
and NDK versions. It was checked by building the APK on Ubuntu 24.04 with JDK 17,
SDK 35, build-tools 35 and NDK 27.2.12479018.

## Game data

X-COM: Enforcer data is copyrighted. Do not commit it and do not put it in the
APK. Copy it from your own GOG or retail install. See `android/README.md` for the
place the app will look for it.

## What comes next

1. Add an Android window and input backend. SDL2 for Android is the shortest path.
2. Add an OpenGL ES 3 or Vulkan render path.
3. Build OpenAL Soft for Android, or add a null audio device.
4. Add a JNI entry point that starts `GameApp` on a background thread.
5. Load the game folder from app storage.

## Credits

- SurrealEngine by dpjudas and the contributors.
- Unreal Engine 1 by Epic Games.
- X-COM: Enforcer by MicroProse and Infogrames.
