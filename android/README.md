# Android APK

This folder holds the Android build of the X-COM: Enforcer port.

## State

The APK builds and installs. It does **not** run the game yet.
It shows a status screen that lists what is still missing.

The native library `libsurrealengine_android.so` is an empty shell today. The
engine itself does not compile for Android yet: the configure step stops at
`SurrealWidgets/CMakeLists.txt:22` because Android has no desktop OpenGL
library. Android needs EGL and OpenGL ES, or Vulkan.

## What the APK does today

- Starts a full screen landscape activity.
- Loads the native library and shows the port status.
- Tells the user where to put the GOG install.

## Build

You need:

- JDK 17
- Android SDK with platform 35 and build-tools 35
- Android NDK 27.2.12479018
- CMake 3.22.1 (the SDK installs it on the first build)

Set the SDK path in `android/local.properties`:

```
sdk.dir=/path/to/Android/Sdk
```

Then build:

```
cd android
./gradlew assembleDebug      # or: gradle assembleDebug
```

The APK is at `android/app/build/outputs/apk/debug/app-debug.apk`.

Install it with `adb install -r app-debug.apk`.

Only `arm64-v8a` is built. Add other ABIs in `app/build.gradle` if needed.

## What is still missing for a playable APK

1. **Window and input.** `SurrealWidgets` has an SDL2 backend. Build SDL2 for
   Android and use it. A touch screen and a game pad must map to the keys the
   game wants.
2. **Render path.** The OpenGL device uses desktop GL 3.2. Either add a GLES
   path or make the Vulkan device the Android default.
3. **Audio.** The engine links the system OpenAL on Linux. Android has no
   OpenAL, so `Thirdparty/openal-soft` must build for Android too.
4. **Game data.** The GOG data is many files. The user copies it to
   `/sdcard/Android/data/org.surrealengine.xcomenforcer/files/Enforcer`, or the
   app unpacks it on first start. Do not put the game data in the APK.
5. **Engine entry point.** `MainGame.cpp` starts `GameApp`. The APK needs a JNI
   entry that starts the same code on a background thread.

## Game data

X-COM: Enforcer data is copyrighted. Do not commit it. The user must copy it
from their own GOG or retail install.
