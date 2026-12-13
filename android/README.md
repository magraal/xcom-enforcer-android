# Android APK

This folder holds the Android build of the X-COM: Enforcer port.

## State

The APK now contains the real engine. It builds the whole engine for arm64 with
SDL2, Vulkan and OpenAL Soft, and starts it from `MainActivity`.

What is wired up:

- **Window and input:** SDL2 for Android. SDLActivity makes the window, the
  surface and the input events. A tap becomes a mouse click.
- **Renderer:** the Vulkan device. The default render device is Vulkan.
- **Audio:** OpenAL Soft, built for Android.
- **Game data:** read from
  `/sdcard/Android/data/org.surrealengine.xcomenforcer/files/Enforcer`.
- **Touch bar:** two buttons in the top left corner. `ESC` sends the Escape
  key, which opens and closes the game menu. `DATA` shows the game-data path
  and opens a folder picker.
- **Game folder:** the app uses the default folder, or the folder the user
  picks with `DATA`. The pick is saved and the app restarts on it. Android 11
  and newer ask for "All files access" first, so the engine can read any
  folder on the phone.
- **Start:** the app starts the first mission (`Map00`) directly. If the folder
  has no game data, the app shows the exact path it looked in and stays open
  so the user can pick a folder.

Not checked yet: the APK was built here, but it was not started on a phone or
an emulator. The first run on a device will show what still fails.

## Install

1. Copy the GOG install into the app folder:
   `/sdcard/Android/data/org.surrealengine.xcomenforcer/files/Enforcer`
   The folder must hold `System`, `Maps`, `Textures`, `Sounds` and `Music`.
2. Install `app-debug.apk` (`adb install -r app-debug.apk`).
3. Start the app. It opens the first mission.

## Build

You need JDK 17, Android SDK platform 35, build-tools 35, NDK 27.2.12479018 and
CMake 3.22.1.

```
cd android
echo "sdk.dir=/path/to/Android/Sdk" > local.properties
./gradlew assembleDebug
```

The APK is at `android/app/build/outputs/apk/debug/app-debug.apk`.

Only `arm64-v8a` is built. The device needs Vulkan (Android 7 or newer).

## Known gaps

1. Only ESC has a touch button. Other keys still need a keyboard or a game pad.
2. The widget theme file `SurrealEngine.pk3` is not in the APK. The game does
   not need it, but the launcher and the message dialogs do.
3. The game data must be copied by hand.
4. No game pad or on-screen controls yet.

## Game data

X-COM: Enforcer data is copyrighted. Do not commit it. The user must copy it
from their own GOG or retail install.
