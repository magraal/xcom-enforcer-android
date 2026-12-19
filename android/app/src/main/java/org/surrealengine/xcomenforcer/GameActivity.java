package org.surrealengine.xcomenforcer;

import android.Manifest;
import android.app.Activity;
import android.app.AlarmManager;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.method.ScrollingMovementMethod;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.content.pm.ActivityInfo;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * Entry point of the X-COM: Enforcer APK.
 *
 * SDLActivity creates the Android window, the input events and the native
 * thread. The native library "main" starts the engine. The game data is read
 * from a folder on the phone, not from the APK.
 *
 * Touch help on top of the game:
 * - ESC sends the Escape key, which opens the game menu.
 * - DATA shows the game-data path, its state and the last engine errors.
 * - LOG shows the same error text in a scrollable view.
 * - SELECT FOLDER opens the folder picker of Android.
 */
public class GameActivity extends SDLActivity {

    private static final String TAG = "XComEnforcer";
    private static GameActivity sInstance;

    private static final String PREFS = "enforcer";
    private static final String KEY_GAME_DIR = "gameDir";

    // Folders the X-COM: Enforcer install must have. The check ignores case,
    // because some copies use "system" or "maps" with small letters.
    // Music is optional: many installs keep music inside Sounds or omit it.
    private static final String[] REQUIRED_SUBFOLDERS =
        { "System", "Maps", "Textures", "Sounds" };

    private static final int REQUEST_PICK_FOLDER = 1001;
    private static final int REQUEST_STORAGE_PERMISSION = 1002;
    private static final int REQUEST_SAVE_LOG = 1003;

    // True when the app started without "All files access". On return from the
    // settings screen the app restarts, so the engine can read the folder.
    private boolean startedWithoutFolderAccess;

    // True when the engine must not start yet, because access or data
    // is missing. SDLActivity checks this before it starts SDL_main.
    private boolean holdGameStart;

    private WifiManager.MulticastLock multicastLock;

    // The log text that the Save log button writes to a file.
    private String pendingLogToSave = "";


    /**
     * Copies SurrealEngine.pk3 from the APK assets to the app files folder.
     * The APK cannot be read as a normal folder by the native engine, so the
     * loader looks for the copied file in HOME (the files folder).
     */
    private void unpackWidgetResources() {
        File target = new File(getFilesDir(), "SurrealEngine.pk3");
        try {
            if (target.exists() && target.length() > 0) {
                return;
            }
            InputStream in = getAssets().open("SurrealEngine.pk3");
            OutputStream out = new FileOutputStream(target);
            byte[] buffer = new byte[8192];
            int read;
            while ((read = in.read(buffer)) != -1) {
                out.write(buffer, 0, read);
            }
            in.close();
            out.close();
            Log.i(TAG, "Unpacked SurrealEngine.pk3: " + target.getAbsolutePath()
                    + " (" + target.length() + " bytes)");
        } catch (Exception e) {
            // The native loader logs every path it tried when the file is missing.
            Log.e(TAG, "Could not unpack SurrealEngine.pk3 from assets", e);
        }
    }

    /** Returns the last error lines of the engine as plain text. */
    private static native String nativeGetRecentLog(int maxLines);

    /** True when a game menu or dialog is currently open. */
    public static native boolean nativeIsMenuOpen();

    @Override
    protected String[] getArguments() {
        // The engine writes its config next to HOME. The app folder is always
        // writable, so it is a better place than the game folder.
        // HOME also tells the native loader where SurrealEngine.pk3 is.
        SDLActivity.nativeSetenv("HOME", getFilesDir().getAbsolutePath());
        unpackWidgetResources();

        // Launcher passes the chosen folder and settings through Intent extras.
        // Save them so the engine and future launches use them.
        Intent launchIntent = getIntent();
        if (launchIntent != null) {
            String extraDir = launchIntent.getStringExtra("gameDataPath");
            if (extraDir != null && !extraDir.isEmpty()) {
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_GAME_DIR, extraDir).apply();
            }
            String renderer = launchIntent.getStringExtra("renderer");
            if (renderer != null && !renderer.isEmpty()) {
                try { nativeSetRenderer(renderer); } catch (Throwable ignored) {}
            }
            int fps = launchIntent.getIntExtra("targetFps", 60);
            try { nativeSetTargetFps(fps); } catch (Throwable ignored) {}
            boolean optimize = launchIntent.getBooleanExtra("optimize", true);
            try { nativeSetOptimize(optimize); } catch (Throwable ignored) {}

            // Multiplayer / master server settings.
            boolean online = launchIntent.getBooleanExtra("onlineBrowser", true);
            String masterAddr = launchIntent.getStringExtra("masterServerAddress");
            if (masterAddr == null || masterAddr.isEmpty()) masterAddr =
                getSharedPreferences("enforcer", MODE_PRIVATE).getString("masterServerAddress", "master.333networks.com");
            int masterTcp = launchIntent.getIntExtra("masterServerTcpPort", 28900);
            int udpUplink = launchIntent.getIntExtra("udpUplinkPort", 27900);
            String gameName = launchIntent.getStringExtra("gameName");
            if (gameName == null || gameName.isEmpty()) gameName =
                getSharedPreferences("enforcer", MODE_PRIVATE).getString("gameName", "xcomenforcer");
            try { updateMultiplayerIni(getGameDir(this), online, masterAddr, masterTcp, udpUplink, gameName); } catch (Throwable ignored) {}

            // LAN launch override.
            String lanMode = launchIntent.getStringExtra("lanMode");
            if (lanMode != null && !lanMode.isEmpty()) {
                try { nativeSetLanMode(lanMode); } catch (Throwable ignored) {}
                String lanMap = launchIntent.getStringExtra("lanMap");
                if (lanMap != null) try { nativeSetLanMap(lanMap); } catch (Throwable ignored) {}
                String lanJoinIp = launchIntent.getStringExtra("lanJoinIp");
                if (lanJoinIp != null) try { nativeSetLanJoinIp(lanJoinIp); } catch (Throwable ignored) {}
                int lanPort = launchIntent.getIntExtra("lanPort", 7777);
                try { nativeSetLanPort(lanPort); } catch (Throwable ignored) {}
            } else {
                try { nativeSetLanMode(""); } catch (Throwable ignored) {}
            }
        } else {
            boolean prefOpt = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean("optimize", true);
            try { nativeSetOptimize(prefOpt); } catch (Throwable ignored) {}
            boolean online = getSharedPreferences("enforcer", MODE_PRIVATE).getBoolean("onlineBrowser", true);
            String masterAddr = getSharedPreferences("enforcer", MODE_PRIVATE).getString("masterServerAddress", "master.333networks.com");
            int masterTcp = getSharedPreferences("enforcer", MODE_PRIVATE).getInt("masterServerTcpPort", 28900);
            int udpUplink = getSharedPreferences("enforcer", MODE_PRIVATE).getInt("udpUplinkPort", 27900);
            String gameName = getSharedPreferences("enforcer", MODE_PRIVATE).getString("gameName", "xcomenforcer");
            try { updateMultiplayerIni(getGameDir(this), online, masterAddr, masterTcp, udpUplink, gameName); } catch (Throwable ignored) {}
        }

        String dir = getGameDir(this);

        // Give the native engine the root folder before it loads Core.u,
        // Engine.u, Enforcer.ini and User.ini.
        try {
            nativeSetGameFolder(dir);
        } catch (Throwable ignored) {
            // The path is also passed as the first argument below.
        }

        // Start on the menu map (NewEntry) only, so the main menu shows first.
        return new String[] { dir };
    }

    /** Sets the game root folder in the native engine. */
    private static native void nativeSetGameFolder(String path);

    /** Sets the render device the native engine should use (Vulkan/OpenGL). */
    private static native void nativeSetRenderer(String renderer);

    /** Sets the target frame rate the native engine should pace to. */
    private static native void nativeSetTargetFps(int fps);

    /** Turns actor optimization on or off. */
    private static native void nativeSetOptimize(boolean value);

    /** LAN multiplayer launch mode: "host", "join", or "". */
    private static native void nativeSetLanMode(String value);
    private static native void nativeSetLanMap(String value);
    private static native void nativeSetLanJoinIp(String value);
    private static native void nativeSetLanPort(int value);

    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        holdGameStart = needsFolderPermission() || !hasGameData(getGameDir(this));
        super.onCreate(savedInstanceState);
        sInstance = this;
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm != null) {
                multicastLock = wm.createMulticastLock("xcomenforcer");
                multicastLock.setReferenceCounted(false);
                multicastLock.acquire();
            }
        } catch (Throwable ignored) { }
        // Game-engine rotation: lock landscape here too (the manifest also
        // sets userLandscape), hide the status and navigation bars, and
        // never let Android recreate the window on rotation. The native
        // engine owns the projection, viewport and touch mapping.
        try { setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE); } catch (Throwable ignored) {}
        hideSystemBars();
        requestHighestRefreshRate();
        startedWithoutFolderAccess = needsFolderPermission();
        requestLegacyStoragePermission();
        addTouchButtons();
        addTouchOverlay();
        showFolderProblemAtStart();
    }

    /**
     * SDLActivity calls this before it starts the native game.
     * While access or game data is missing, the game does not start.
     * The folder screen on top shows the fix. After the fix the app
     * restarts and this returns true. A fast repeat restart is not
     * the same process, so names and functions register only once.
     */
    @Override
    public boolean shouldStartGame() {
        if (needsFolderPermission() || !hasGameData(getGameDir(this)))
            return false;
        return !holdGameStart;
    }

    /**
     * Asks for the fastest screen rate this phone can show (60, 90,
     * 120 Hz or more). Safe on all Android versions: each step is
     * inside a version check and a try block. If it fails, nothing
     * changes and the game still runs at the normal rate.
     */
    private void requestHighestRefreshRate() {
        try {
            Display display = null;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                display = getDisplay();
            }
            if (display == null) {
                WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
                if (wm != null) display = wm.getDefaultDisplay();
            }
            if (display == null || display.getMode() == null) return;

            Display.Mode best = display.getMode();
            float bestRate = best.getRefreshRate();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                Display.Mode[] modes = display.getSupportedModes();
                if (modes != null) {
                    for (Display.Mode mode : modes) {
                        if (mode != null && mode.getRefreshRate() > bestRate) {
                            best = mode;
                            bestRate = mode.getRefreshRate();
                        }
                    }
                }
            }

            // Preferred mode asks the system for the best rate.
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                    getWindow().getAttributes().preferredDisplayModeId = best.getModeId();
                }
            } catch (Throwable ignored) {
                // Older or odd devices: the frame-rate hint below is enough.
            }

            // Frame rate hint for the surface (Android 11 and newer).
            // mSurface is the SDL surface view in the base activity.
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                        && mSurface != null && mSurface.getHolder() != null
                        && mSurface.getHolder().getSurface() != null) {
                    mSurface.getHolder().getSurface().setFrameRate(
                            bestRate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
                }
            } catch (Throwable ignored) {
                // The hint is a hint only. The game runs without it.
            }
            Log.i(TAG, "Display refresh rate requested: " + bestRate + " Hz");
        } catch (Throwable ignored) {
            // Never let a screen-rate problem stop the game from starting.
        }
    }


    /** Hides status and navigation bars (immersive full screen). */
    private void hideSystemBars() {
        try {
            // FLAG_FULLSCREEN hides the status bar on every Android version,
            // including Android 6. The immersive flags below add the
            // navigation bar and the sticky behaviour.
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
            View decor = getWindow().getDecorView();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                getWindow().setDecorFitsSystemWindows(false);
                try {
                    getWindow().getInsetsController().hide(
                        WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                    getWindow().getInsetsController().setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                } catch (Throwable ignored) {
                }
            } else {
                int flags = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
                decor.setSystemUiVisibility(flags);
            }
        } catch (Throwable ignored) {
        }
    }

    /**
     * SDL asks for portrait or "full user" when the game sets its 320x200
     * window mode. Ignore that and keep the strict landscape lock.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        try { setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE); } catch (Throwable ignored) {}
        hideSystemBars();
    }

    @Override
    protected void onPause() {
        super.onPause();
        releaseMulticastLock();
    }

    @Override
    protected void onDestroy() {
        releaseMulticastLock();
        super.onDestroy();
    }

    private void releaseMulticastLock() {
        try {
            if (multicastLock != null && multicastLock.isHeld()) {
                multicastLock.release();
            }
        } catch (Throwable ignored) { }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        // Android shows the bars again when the window loses and gets focus
        // (dialogs, permission prompts). Hide them every time focus returns.
        if (hasFocus) {
            hideSystemBars();
            getWindow().getDecorView().postDelayed(this::hideSystemBars, 300);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Keep the strict landscape lock after every resume, so the system
        // never rotates or recreates the Activity when auto-rotate is off.
        try { setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE); } catch (Throwable ignored) {}
        hideSystemBars();
        requestHighestRefreshRate();
        // The user gave the permission while the start screen was shown.
        // Start the app again on the same folder so the engine can read it.
        // The fast repeat restart ends the process, so the engine runs
        // once per process and no table fills twice.
        if (startedWithoutFolderAccess && !needsFolderPermission()) {
            startedWithoutFolderAccess = false;
            restartApp();
        }
    }

    /** Shows what blocks the game data, with a way to fix it. */
    private void showFolderProblemAtStart() {
        String dir = getGameDir(this);
        if (needsFolderPermission()) {
            new AlertDialog.Builder(this)
                .setTitle("Folder access")
                .setMessage("The game reads its data from " + dir
                    + ". Android 11 and newer need the \"All files access\" permission for this folder. Tap Open settings, turn on All files access for this app, then come back.")
                .setPositiveButton("Open settings", (d, w) -> openFolderPermission())
                .setNegativeButton("Later", null)
                .show();
            return;
        }
        if (hasGameData(dir))
            return;
        new AlertDialog.Builder(this)
            .setTitle("Game data not found")
            .setMessage(dir + "\n\n" + dataStatus(dir))
            .setPositiveButton("Select Enforcer Folder", (d, w) -> selectEnforcerFolder())
            .setNegativeButton("Close", null)
            .show();
    }

    /** Plain words for the state of the game data folder. */
    private String dataStatus(String dir) {
        if (needsFolderPermission())
            return "The app has no \"All files access\" permission, so it cannot read this folder. Tap Open settings and turn it on.";
        File folder = new File(dir);
        if (!folder.exists())
            return "This folder does not exist. Copy the game data here, or pick the folder that holds it.";
        if (!folder.isDirectory())
            return "This path is a file, not a folder.";
        if (!folder.canRead())
            return "Android does not let the app read this folder.";
        String[] names = folder.list();
        if (names == null)
            return "The folder cannot be listed. Check the \"All files access\" permission.";
        if (names.length == 0)
            return "This folder is empty.";

        List<String> missing = missingSubfolders(dir);
        if (!missing.isEmpty())
            return "These sub folders are missing: " + join(missing)
                + ". Pick the folder that holds System, Maps, Textures and Sounds.";

        return "The game data looks complete.";
    }

    /** Folder the app reads the game data from. */
    static String getGameDir(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(PREFS, MODE_PRIVATE);
        String saved = prefs.getString(KEY_GAME_DIR, null);
        if (saved != null && !saved.isEmpty())
            return saved;
        return defaultGameDir(context);
    }

    /** The game data folder on the shared storage: /sdcard/Enforcer. */
    static String defaultGameDir(Context context) {
        return new File(android.os.Environment.getExternalStorageDirectory(), "Enforcer")
            .getAbsolutePath();
    }

    /** Finds a sub folder and accepts small and large letters. */
    static File findSubfolder(File parent, String name) {
        File direct = new File(parent, name);
        if (direct.isDirectory())
            return direct;
        File[] entries = parent.listFiles();
        if (entries != null) {
            for (File entry : entries) {
                if (entry.isDirectory() && entry.getName().equalsIgnoreCase(name))
                    return entry;
            }
        }
        return null;
    }

    /** Names of the required sub folders that are not in the folder. */
    public static List<String> missingSubfolders(String dir) {
        List<String> missing = new ArrayList<>();
        File root = new File(dir);
        for (String name : REQUIRED_SUBFOLDERS) {
            if (findSubfolder(root, name) == null)
                missing.add(name);
        }
        return missing;
    }

    /** The engine needs at least System, Maps and Enforcer.u to start. */
    public static boolean hasGameData(String dir) {
        File root = new File(dir);
        File system = findSubfolder(root, "System");
        File maps = findSubfolder(root, "Maps");
        if (system == null || maps == null)
            return false;
        return containsFile(system, "Enforcer.u");
    }

    /** Update the active .ini files with multiplayer/master server settings. */
    public static void updateMultiplayerIni(String gameDir, boolean online,
            String masterAddr, int masterTcp, int udpUplink, String gameName) {
        if (gameDir == null || gameDir.isEmpty()) return;
        if (masterAddr == null || masterAddr.isEmpty()) masterAddr = "master.333networks.com";
        if (gameName == null || gameName.isEmpty()) gameName = "xcomenforcer";
        if (masterTcp <= 0) masterTcp = 28900;
        if (udpUplink <= 0) udpUplink = 27900;

        String[] iniNames = new String[] { "XCom.ini", "Enforcer.ini", "Default.ini" };
        File system = findSubfolder(new File(gameDir), "System");
        if (system == null) return;
        for (String iniName : iniNames) {
            File iniFile = new File(system, iniName);
            if (!iniFile.exists() || !iniFile.isFile()) continue;
            try {
                String text = readFileText(iniFile);
                text = applyMultiplayerIni(text, online, masterAddr, masterTcp, udpUplink, gameName);
                writeFileText(iniFile, text);
            } catch (Throwable ignored) {
            }
        }
    }

    private static String readFileText(File f) throws Exception {
        java.io.FileInputStream in = new java.io.FileInputStream(f);
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int r;
        while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
        in.close();
        return new String(out.toByteArray(), java.nio.charset.StandardCharsets.UTF_8);
    }

    private static void writeFileText(File f, String text) throws Exception {
        java.io.FileOutputStream out = new java.io.FileOutputStream(f);
        out.write(text.getBytes(java.nio.charset.StandardCharsets.UTF_8));
        out.close();
    }

    private static String applyMultiplayerIni(String text, boolean online,
            String masterAddr, int masterTcp, int udpUplink, String gameName) {
        // Ensure sections exist and update relevant lines.
        // Work line by line.
        String[] lines = text.split("\n", -1);
        StringBuilder sb = new StringBuilder();
        String section = "";
        boolean hasUBrowserAll = false;
        boolean hasGameEngine = false;
        boolean hasIpServerUplink = false;
        // First pass: detect sections.
        for (String line : lines) {
            String t = line.trim();
            if (t.startsWith("[") && t.endsWith("]")) {
                String s = t.substring(1, t.length() - 1);
                if (s.equalsIgnoreCase("UBrowserAll")) hasUBrowserAll = true;
                if (s.equalsIgnoreCase("Engine.GameEngine")) hasGameEngine = true;
                if (s.equalsIgnoreCase("IpServer.UdpServerUplink")) hasIpServerUplink = true;
            }
        }

        // If sections missing, append them.
        // We'll do in-place updates; append missing sections at end.
        StringBuilder out = new StringBuilder();
        section = "";
        boolean inUBrowserAll = false;
        boolean inGameEngine = false;
        boolean inIpServerUplink = false;
        boolean wroteUBrowserFactory = false;
        boolean wroteUplinkInGameEngine = false;
        for (int i = 0; i < lines.length; i++) {
            String line = lines[i];
            String t = line.trim();
            if (t.startsWith("[") && t.endsWith("]")) {
                // Leaving a section: if UBrowserAll and factory not written, append.
                if (inUBrowserAll && !wroteUBrowserFactory) {
                    out.append("ListFactories[0]=UBrowser.UBrowserGSpyFact,MasterServerAddress=").append(masterAddr)
                       .append(",MasterServerTCPPort=").append(masterTcp)
                       .append(",Region=0,GameName=").append(gameName).append("\n");
                    wroteUBrowserFactory = true;
                }
                if (inGameEngine && !wroteUplinkInGameEngine && online) {
                    // append a ServerActors line for uplink if none found
                }
                section = t.substring(1, t.length() - 1);
                inUBrowserAll = section.equalsIgnoreCase("UBrowserAll");
                inGameEngine = section.equalsIgnoreCase("Engine.GameEngine");
                inIpServerUplink = section.equalsIgnoreCase("IpServer.UdpServerUplink");
                out.append(line).append("\n");
                // If entering IpServer.UdpServerUplink, we will update lines.
                continue;
            }
            // Inside UBrowserAll: update ListFactories[0].
            if (inUBrowserAll && t.toLowerCase().startsWith("listfactories[0]")) {
                if (online) {
                    out.append("ListFactories[0]=UBrowser.UBrowserGSpyFact,MasterServerAddress=").append(masterAddr)
                       .append(",MasterServerTCPPort=").append(masterTcp)
                       .append(",Region=0,GameName=").append(gameName).append("\n");
                } else {
                    out.append("ListFactories[0]=\n");
                }
                wroteUBrowserFactory = true;
                continue;
            }
            // Inside Engine.GameEngine: update ServerActors uplink line.
            if (inGameEngine && t.toLowerCase().startsWith("serveractors=") && t.toLowerCase().contains("udpserveruplink")) {
                out.append("ServerActors=IpServer.UdpServerUplink MasterServerAddress=").append(masterAddr)
                   .append(" MasterServerPort=").append(udpUplink).append("\n");
                wroteUplinkInGameEngine = true;
                continue;
            }
            // Inside IpServer.UdpServerUplink: update keys.
            if (inIpServerUplink) {
                if (t.toLowerCase().startsWith("masterserveraddress=")) {
                    out.append("MasterServerAddress=").append(masterAddr).append("\n");
                    continue;
                }
                if (t.toLowerCase().startsWith("masterserverport=") || t.toLowerCase().startsWith("masterservertcpport=")) {
                    out.append("MasterServerPort=").append(udpUplink).append("\n");
                    continue;
                }
                if (t.toLowerCase().startsWith("gamename=")) {
                    out.append("GameName=").append(gameName).append("\n");
                    continue;
                }
            }
            out.append(line).append("\n");
        }

        // Handle trailing section updates.
        if (inUBrowserAll && !wroteUBrowserFactory) {
            out.append("ListFactories[0]=UBrowser.UBrowserGSpyFact,MasterServerAddress=").append(masterAddr)
               .append(",MasterServerTCPPort=").append(masterTcp)
               .append(",Region=0,GameName=").append(gameName).append("\n");
            wroteUBrowserFactory = true;
        }

        text = out.toString();

        // Append missing sections.
        StringBuilder append = new StringBuilder();
        if (!hasUBrowserAll) {
            append.append("\n[UBrowserAll]\n");
            if (online) {
                append.append("ListFactories[0]=UBrowser.UBrowserGSpyFact,MasterServerAddress=").append(masterAddr)
                     .append(",MasterServerTCPPort=").append(masterTcp)
                     .append(",Region=0,GameName=").append(gameName).append("\n");
            } else {
                append.append("ListFactories[0]=\n");
            }
            append.append("bHidden=True\n");
            append.append("bFallbackFactories=True\n");
        }
        if (!hasIpServerUplink) {
            append.append("\n[IpServer.UdpServerUplink]\n");
            append.append("MasterServerAddress=").append(masterAddr).append("\n");
            append.append("MasterServerPort=").append(udpUplink).append("\n");
            append.append("GameName=").append(gameName).append("\n");
        }
        if (append.length() > 0) {
            text = text.trim() + "\n" + append.toString();
        }

        return text;
    }

    /** True when a file with the given name exists in the folder (any case). */
    public static boolean containsFile(File folder, String name) {
        if (folder == null || !folder.isDirectory())
            return false;
        File[] entries = folder.listFiles();
        if (entries == null)
            return false;
        for (File entry : entries) {
            if (entry.isFile() && entry.getName().equalsIgnoreCase(name))
                return true;
        }
        return false;
    }

    private static String join(List<String> list) {
        StringBuilder text = new StringBuilder();
        for (int i = 0; i < list.size(); i++) {
            if (i > 0)
                text.append(", ");
            text.append(list.get(i));
        }
        return text.toString();
    }

    private void addTouchButtons() {
        if (mLayout == null)
            return;

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setAlpha(0.6f);

        Button esc = makeButton("ESC");
        esc.setOnClickListener(v -> sendEscape());
        bar.addView(esc);

        Button data = makeButton("DATA");
        data.setOnClickListener(v -> showDataMenu());
        bar.addView(data);

        Button log = makeButton("LOG");
        log.setOnClickListener(v -> showLogMenu());
        bar.addView(log);

        Button folder = makeButton("SELECT FOLDER");
        folder.setOnClickListener(v -> selectEnforcerFolder());
        bar.addView(folder);

        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        params.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        int margin = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 8,
            getResources().getDisplayMetrics());
        params.setMargins(margin, margin, margin, margin);
        mLayout.addView(bar, params);
    }

    private void addTouchOverlay() {
        if (mLayout == null)
            return;
        TouchOverlayView overlay = new TouchOverlayView(this);
        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        mLayout.addView(overlay, params);
    }

    /**
     * A full-screen launcher shown before the game starts. It uses the blue
     * X-COM: Enforcer color and offers two actions: pick a game folder and
     * start the game. Start removes the overlay so the game below can be
     * used.
     */
    private Button makeButton(String text) {
        Button button = new Button(this);
        button.setText(text);
        button.setTextSize(13);
        button.setGravity(Gravity.CENTER);
        button.setTextColor(Color.WHITE);
        button.setBackgroundColor(Color.argb(150, 0, 0, 0));
        int pad = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 6,
            getResources().getDisplayMetrics());
        button.setPadding(pad * 2, pad / 2, pad * 2, pad / 2);
        button.setMinimumWidth(0);
        button.setMinimumHeight(0);
        return button;
    }

    /** Sends one Escape key stroke to the engine. */
    private void sendEscape() {
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_ESCAPE);
        new Handler(Looper.getMainLooper()).postDelayed(
            () -> SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ESCAPE), 80);
    }

    private void showDataMenu() {
        String dir = getGameDir(this);
        AlertDialog.Builder builder = new AlertDialog.Builder(this);
        builder.setTitle("Game data");
        builder.setMessage(dir + "\n\n" + dataStatus(dir)
            + "\n\n=== Last errors ===\n" + lastErrorText(12));
        builder.setPositiveButton("Select Enforcer Folder", (d, w) -> selectEnforcerFolder());
        builder.setNegativeButton("See log", (d, w) -> showLogMenu());
        builder.setNeutralButton("Send ESC", (d, w) -> sendEscape());
        builder.show();
    }

    /** The last error lines of the engine, or a short note when there are none. */
    private String lastErrorText(int maxLines) {
        try {
            String text = nativeGetRecentLog(maxLines);
            if (text != null && !text.trim().isEmpty())
                return text.trim();
        } catch (Throwable ignored) {
            // The engine may not be started yet.
        }
        return "(no errors recorded yet)";
    }

    /** Shows the last errors and engine log lines in a scrolling text view. */
    private void showLogMenu() {
        String text = "Game folder: " + getGameDir(this) + "\n" + dataStatus(getGameDir(this))
            + "\n\n" + lastErrorText(120);
        pendingLogToSave = text;

        TextView view = new TextView(this);
        view.setText(text);
        view.setTextSize(13);
        view.setTypeface(android.graphics.Typeface.MONOSPACE);
        int pad = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 12,
            getResources().getDisplayMetrics());
        view.setPadding(pad, pad, pad, pad);
        view.setMovementMethod(new ScrollingMovementMethod());

        ScrollView scroll = new ScrollView(this);
        scroll.addView(view);

        AlertDialog.Builder builder = new AlertDialog.Builder(this);
        builder.setTitle("Engine log");
        builder.setView(scroll);
        builder.setPositiveButton("Save log to file", (d, w) -> saveLogToFile());
        builder.setNegativeButton("Copy log", (d, w) -> copyLogToClipboard());
        builder.setNeutralButton("Close", null);
        builder.show();
    }

    /** Copies the log text to the clipboard, so the user can send it. */
    private void copyLogToClipboard() {
        ClipboardManager clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (clipboard == null) {
            Toast.makeText(this, "Cannot open the clipboard.", Toast.LENGTH_LONG).show();
            return;
        }
        clipboard.setPrimaryClip(ClipData.newPlainText("XComEnforcer log", getLogToSave()));
        Toast.makeText(this, "Log copied. Paste it into a chat or a mail.", Toast.LENGTH_LONG).show();
    }

    private String getLogToSave() {
        String text = pendingLogToSave;
        if (text == null || text.isEmpty())
            text = "Game folder: " + getGameDir(this) + "\n" + dataStatus(getGameDir(this))
                + "\n\n" + lastErrorText(250);
        return text;
    }

    /**
     * Saves the log text to a file. First tries the system save-to-file dialog
     * (works with no permission). Cards without "All files access" can use
     * the fallback file in the app folder.
     */
    private void saveLogToFile() {
        pendingLogToSave = getLogToSave();
        try {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_TITLE, suggestLogFileName());
            startActivityForResult(intent, REQUEST_SAVE_LOG);
        } catch (Exception e) {
            // No file manager on the phone. Write the file directly.
            writeLogFileDirectly();
        }
    }

    /** Writes the log to a text file that the user can find on the phone. */
    private void writeLogFileDirectly() {
        String name = suggestLogFileName();
        File target = null;
        if (!needsFolderPermission()) {
            File folder = new File(getGameDir(this));
            if (folder.isDirectory() && folder.canWrite())
                target = new File(folder, name);
        }
        if (target == null)
            target = new File(getFilesDir(), name);

        try {
            try (FileOutputStream out = new FileOutputStream(target)) {
                out.write(getLogToSave().getBytes(StandardCharsets.UTF_8));
            }
            Log.i(TAG, "Log saved to " + target.getAbsolutePath());
            Toast.makeText(this, "Log saved: " + name, Toast.LENGTH_LONG).show();
        } catch (Exception e) {
            Log.e(TAG, "Cannot save the log file: " + e.getMessage());
            Toast.makeText(this, "Cannot save the log file. Try Copy log instead.", Toast.LENGTH_LONG).show();
        }
    }

    /** Offers to send the log text with another app (mail, chat, ...). */
    private void shareLogText() {
        try {
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT, "XComEnforcer log");
            intent.putExtra(Intent.EXTRA_TEXT, getLogToSave());
            startActivity(Intent.createChooser(intent, "Send log"));
        } catch (Exception e) {
            Toast.makeText(this, "Cannot share the log text.", Toast.LENGTH_LONG).show();
        }
    }

    /** File name for the saved log, with the current date and time. */
    private String suggestLogFileName() {
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        return "XComEnforcer-log-" + stamp + ".txt";
    }

    /** Opens the system folder picker, or the built-in browser as a fallback. */
    private void selectEnforcerFolder() {
        if (needsFolderPermission()) {
            new AlertDialog.Builder(this)
                .setTitle("Folder access")
                .setMessage("Android 11 and newer need the \"All files access\" permission before the game can read any folder on the phone. Give this app that permission, then pick the folder again.")
                .setPositiveButton("Open settings", (d, w) -> openFolderPermission())
                .setNegativeButton("Cancel", null)
                .show();
            return;
        }

        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(intent, REQUEST_PICK_FOLDER);
        } catch (Exception e) {
            // No file manager on the phone. Use the simple folder list.
            browseForGameFolder();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_SAVE_LOG) {
            if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null) {
                writeLogToUri(data.getData());
            } else {
                // The user picked nothing. Write it directly or share the text.
                new AlertDialog.Builder(this)
                    .setTitle("Save log")
                    .setMessage("No file was picked. You can save the log in the app folder, or share the text.")
                    .setPositiveButton("App folder", (d, w) -> writeLogFileDirectly())
                    .setNegativeButton("Share", (d, w) -> shareLogText())
                    .setNeutralButton("Cancel", null)
                    .show();
            }
            return;
        }
        if (requestCode != REQUEST_PICK_FOLDER)
            return;
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) {
            // The user picked nothing. Let the user browse the folders here.
            browseForGameFolder();
            return;
        }

        Uri uri = data.getData();
        String path = pathFromTreeUri(uri);
        if (path == null) {
            Toast.makeText(this, "Android did not give a normal folder path. Use the simple folder list.", Toast.LENGTH_LONG).show();
            browseForGameFolder();
            return;
        }
        if (hasGameData(path)) {
            chooseFolder(new File(path));
        } else {
            // The picked folder might be the parent. Look one level down.
            File nested = findNestedGameFolder(new File(path));
            if (nested != null)
                chooseFolder(nested);
            else {
                Toast.makeText(this, dataStatus(path), Toast.LENGTH_LONG).show();
                chooseFolder(new File(path));
            }
        }
    }

    /** Finds a sub folder that holds the game data, one level below. */
    private static File findNestedGameFolder(File root) {
        File[] entries = root.listFiles();
        if (entries == null)
            return null;
        for (File entry : entries) {
            if (entry.isDirectory() && hasGameData(entry.getAbsolutePath()))
                return entry;
        }
        return null;
    }

    /** Turns a folder tree URI into /storage/emulated/0/... when possible. */
    static String pathFromTreeUri(Uri uri) {
        try {
            String docId = DocumentsContract.getTreeDocumentId(uri);
            String[] parts = docId.split(":", 2);
            String volume = parts[0];
            String relative = parts.length > 1 ? parts[1] : "";
            File base;
            if (volume.equalsIgnoreCase("primary") || volume.equalsIgnoreCase("home"))
                base = Environment.getExternalStorageDirectory();
            else
                base = new File("/storage/" + volume);
            File folder = relative.isEmpty() ? base : new File(base, relative);
            if (folder.isDirectory())
                return folder.getAbsolutePath();
        } catch (Exception ignored) {
        }
        return null;
    }

    /** Writes the log text to the file the user picked in the save dialog. */
    private void writeLogToUri(Uri uri) {
        try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
            if (out == null)
                throw new IllegalStateException("No output stream");
            out.write(getLogToSave().getBytes(StandardCharsets.UTF_8));
            Toast.makeText(this, "Log saved.", Toast.LENGTH_LONG).show();
        } catch (Exception e) {
            Log.e(TAG, "Cannot write the log file: " + e.getMessage());
            Toast.makeText(this, "Cannot save the log file. Try Copy log instead.", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQUEST_STORAGE_PERMISSION && !needsFolderPermission()) {
            // The engine may already run. Start again so it can read the files.
            restartApp();
        }
    }

    private boolean needsFolderPermission() {
        if (Build.VERSION.SDK_INT < 30)
            return false;
        return !Environment.isExternalStorageManager();
    }

    /** Android 10 and older use the normal storage permission. */
    private void requestLegacyStoragePermission() {
        if (Build.VERSION.SDK_INT < 23 || Build.VERSION.SDK_INT >= 30)
            return;
        if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
            == PackageManager.PERMISSION_GRANTED)
            return;
        requestPermissions(new String[] {
            Manifest.permission.READ_EXTERNAL_STORAGE,
            Manifest.permission.WRITE_EXTERNAL_STORAGE
        }, REQUEST_STORAGE_PERMISSION);
    }

    private void openFolderPermission() {
        if (Build.VERSION.SDK_INT < 30)
            return;
        try {
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
            intent.setData(Uri.parse("package:" + getPackageName()));
            startActivity(intent);
        } catch (Exception e) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            } catch (Exception ignored) {
                Toast.makeText(this, "Cannot open the settings screen.", Toast.LENGTH_LONG).show();
            }
        }
    }

    /** Opens the folder list at the current game folder, or at the phone storage. */
    private void browseForGameFolder() {
        File start = new File(getGameDir(this));
        while (start != null && !start.isDirectory())
            start = start.getParentFile();
        if (start == null)
            start = Environment.getExternalStorageDirectory();
        browse(start);
    }

    /** Simple folder list: "use this folder", "..", then the sub folders. */
    private void browse(File dir) {
        File parent = dir.getParentFile();
        List<File> folders = new ArrayList<>();
        File[] entries = dir.listFiles();
        if (entries != null) {
            for (File entry : entries) {
                if (entry.isDirectory() && !entry.getName().startsWith(".") && entry.canRead())
                    folders.add(entry);
            }
        }
        Collections.sort(folders, (a, b) -> a.getName().toLowerCase(Locale.ROOT)
            .compareTo(b.getName().toLowerCase(Locale.ROOT)));

        final int firstFolder = 1 + (parent != null ? 1 : 0);
        List<String> labels = new ArrayList<>();
        labels.add("Use this folder");
        if (parent != null)
            labels.add(".. (up)");
        for (File folder : folders)
            labels.add(folder.getName() + "/");

        new AlertDialog.Builder(this)
            .setTitle(dir.getAbsolutePath())
            .setItems(labels.toArray(new String[0]), (d, which) -> {
                if (which == 0)
                    chooseFolder(dir);
                else if (parent != null && which == 1)
                    browse(parent);
                else
                    browse(folders.get(which - firstFolder));
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void chooseFolder(File dir) {
        String path = dir.getAbsolutePath();
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(KEY_GAME_DIR, path).apply();
        List<String> missing = missingSubfolders(path);
        if (!missing.isEmpty())
            Toast.makeText(this, dataStatus(path), Toast.LENGTH_LONG).show();
        restartApp();
    }

    /** Restarts the app so the engine starts again on the new folder. */
    private void restartApp() {
        Intent intent = new Intent(this, GameActivity.class);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        PendingIntent pending = PendingIntent.getActivity(this, 0, intent,
            PendingIntent.FLAG_CANCEL_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        AlarmManager alarm = (AlarmManager) getSystemService(Context.ALARM_SERVICE);
        if (alarm != null)
            alarm.set(AlarmManager.RTC, System.currentTimeMillis() + 500, pending);
        finish();
        System.exit(0);
    }
}
