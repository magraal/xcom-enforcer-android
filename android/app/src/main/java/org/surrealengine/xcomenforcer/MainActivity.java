package org.surrealengine.xcomenforcer;

import android.app.Activity;
import android.app.AlarmManager;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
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
 * - DATA shows the game-data path, or picks another folder on the phone.
 */
public class MainActivity extends SDLActivity {

    private static final String PREFS = "enforcer";
    private static final String KEY_GAME_DIR = "gameDir";

    // True when the app started without "All files access". On return from the
    // settings screen the app restarts, so the engine can read the folder.
    private boolean startedWithoutFolderAccess;

    @Override
    protected String[] getArguments() {
        // The engine writes its config next to HOME. The app folder is always
        // writable, so it is a better place than the game folder.
        SDLActivity.nativeSetenv("HOME", getFilesDir().getAbsolutePath());
        return new String[] { getGameDir(this), "--url", "Map00" };
    }

    @Override
    protected void onCreate(android.os.Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        startedWithoutFolderAccess = needsFolderPermission();
        addTouchButtons();
        showFolderProblemAtStart();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // The user gave the permission while the engine was already running.
        // Start the app again on the same folder so the engine can read it.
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
            .setPositiveButton("Choose folder", (d, w) -> browseForGameFolder())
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
        return "This folder has no System or Maps sub folder. Pick the folder that holds them.";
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

    private static boolean hasGameData(String dir) {
        return new File(dir, "System").isDirectory() || new File(dir, "Maps").isDirectory();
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

        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        params.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        int margin = (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 8,
            getResources().getDisplayMetrics());
        params.setMargins(margin, margin, margin, margin);
        mLayout.addView(bar, params);
    }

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
        builder.setMessage(dir + "\n\n" + dataStatus(dir));
        builder.setPositiveButton("Choose folder", (d, w) -> requestFolderAccess());
        builder.setNegativeButton("Send ESC", (d, w) -> sendEscape());
        builder.setNeutralButton("Close", null);
        builder.show();
    }

    private void requestFolderAccess() {
        if (needsFolderPermission()) {
            new AlertDialog.Builder(this)
                .setTitle("Folder access")
                .setMessage("Android 11 and newer need the \"All files access\" permission before the game can read any folder on the phone. Give this app that permission, then pick the folder again.")
                .setPositiveButton("Open settings", (d, w) -> openFolderPermission())
                .setNegativeButton("Cancel", null)
                .show();
            return;
        }

        browseForGameFolder();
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

    private boolean needsFolderPermission() {
        if (Build.VERSION.SDK_INT < 30)
            return false;
        return !Environment.isExternalStorageManager();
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
        if (!hasGameData(path)) {
            Toast.makeText(this, dataStatus(path), Toast.LENGTH_LONG).show();
        }
        restartApp();
    }

    /** Restarts the app so the engine starts again on the new folder. */
    private void restartApp() {
        Intent intent = new Intent(this, MainActivity.class);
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
