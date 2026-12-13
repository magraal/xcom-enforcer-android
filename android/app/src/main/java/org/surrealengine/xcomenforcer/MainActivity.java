package org.surrealengine.xcomenforcer;

import org.libsdl.app.SDLActivity;

/**
 * Entry point of the X-COM: Enforcer APK.
 *
 * SDLActivity creates the Android window, the input events and the native
 * thread. The native library "main" starts the engine. The game data is read
 * from the app folder, not from the APK.
 *
 * The first mission is started directly. The game menu needs a keyboard (ESC),
 * and a touch screen has none yet.
 */
public class MainActivity extends SDLActivity {

    @Override
    protected String[] getArguments() {
        String appDir = getExternalFilesDir(null) != null
            ? getExternalFilesDir(null).getAbsolutePath()
            : getFilesDir().getAbsolutePath();
        return new String[] { appDir + "/Enforcer", "--url", "Map00" };
    }
}
