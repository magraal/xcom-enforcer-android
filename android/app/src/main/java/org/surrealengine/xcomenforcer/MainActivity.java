package org.surrealengine.xcomenforcer;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.widget.TextView;

/**
 * Entry point of the X-COM: Enforcer APK.
 *
 * At the moment it shows the status of the port and the place where the game
 * data must be put. The game loop is not wired up yet: the engine has no
 * Android window and no Android audio driver.
 */
public class MainActivity extends Activity {

    static {
        System.loadLibrary("surrealengine_android");
    }

    private static native String getStatus();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        String status;
        try {
            status = getStatus();
        } catch (Throwable e) {
            status = "Native library error: " + e;
            Log.e("XComEnforcer", status);
        }

        TextView view = new TextView(this);
        view.setText(status);
        view.setTextIsSelectable(true);
        view.setPadding(48, 48, 48, 48);
        setContentView(view);
    }
}
