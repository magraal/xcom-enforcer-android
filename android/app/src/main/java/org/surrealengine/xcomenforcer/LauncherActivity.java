package org.surrealengine.xcomenforcer;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.List;

/**
 * Standalone launcher. No engine, audio or rendering starts here.
 * The engine starts only when the user taps PLAY, which launches
 * GameActivity with the chosen settings.
 */
public class LauncherActivity extends Activity {

    private static final String TAG = "XComEnforcerLauncher";
    private static final String PREFS = "enforcer";
    private static final String KEY_GAME_DIR = "gameDir";
    private static final String KEY_RENDERER = "renderer"; // "Vulkan" or "OpenGL"
    private static final String KEY_FPS = "targetFps";    // 30 or 60
    private static final String KEY_OPTIMIZE = "optimize"; // actor tick optimization

    private static final int REQUEST_PICK_FOLDER = 2001;
    private static final int REQUEST_STORAGE_PERMISSION = 2002;

    private TextView statusText;
    private TextView pathText;
    private Button playButton;
    private Button vulkanButton;
    private Button glButton;
    private Button fps30Button;
    private Button fps60Button;
    private Button optimizeOnButton;
    private Button optimizeOffButton;

    private String gameDir;
    private String renderer = "OpenGL";
    private int targetFps = 60;
    private boolean optimize = true;

    private boolean vulkanSupported = false;

    @Override
    protected void onResume() {
        super.onResume();
        // Permission screens and folder pickers return here. Re-check the
        // folder and its status so the UI does not stay stale.
        if (statusText != null) {
            updateStatus();
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        hideSystemBars();

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        gameDir = prefs.getString(KEY_GAME_DIR, GameActivity.defaultGameDir(this));
        renderer = prefs.getString(KEY_RENDERER, "OpenGL");
        targetFps = prefs.getInt(KEY_FPS, 60);
        optimize = prefs.getBoolean(KEY_OPTIMIZE, true);

        vulkanSupported = isVulkanSupported();
        if (!vulkanSupported && "Vulkan".equals(renderer)) {
            renderer = "OpenGL";
        }

        buildUi();
        requestStorageIfNeeded();
        updateStatus();
    }

    private boolean isVulkanSupported() {
        PackageManager pm = getPackageManager();
        // Android reports Vulkan support through these system features.
        return pm.hasSystemFeature("android.hardware.vulkan.level")
            || pm.hasSystemFeature("android.hardware.vulkan.compute");
    }

    private void hideSystemBars() {
        try {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
            View decor = getWindow().getDecorView();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                getWindow().setDecorFitsSystemWindows(false);
                try {
                    getWindow().getInsetsController().hide(
                        android.view.WindowInsets.Type.statusBars()
                            | android.view.WindowInsets.Type.navigationBars());
                } catch (Throwable ignored) {
                }
            } else {
                int flags = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION;
                decor.setSystemUiVisibility(flags);
            }
        } catch (Throwable ignored) {
        }
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setBackgroundColor(Color.rgb(0, 40, 110));
        root.setPadding(dp(24), dp(16), dp(24), dp(16));

        TextView title = new TextView(this);
        title.setText("X-COM: ENFORCER");
        title.setTextSize(28);
        title.setTextColor(Color.WHITE);
        title.setGravity(Gravity.CENTER);
        root.addView(title);

        TextView subtitle = new TextView(this);
        subtitle.setText("Launcher");
        subtitle.setTextSize(14);
        subtitle.setTextColor(Color.rgb(180, 200, 255));
        subtitle.setGravity(Gravity.CENTER);
        subtitle.setPadding(0, 0, 0, dp(16));
        root.addView(subtitle);

        // Folder section
        TextView folderLabel = new TextView(this);
        folderLabel.setText("Game data folder");
        folderLabel.setTextSize(14);
        folderLabel.setTextColor(Color.WHITE);
        folderLabel.setPadding(0, 0, 0, dp(4));
        root.addView(folderLabel);

        pathText = new TextView(this);
        pathText.setTextSize(12);
        pathText.setTextColor(Color.rgb(200, 220, 255));
        pathText.setPadding(dp(8), dp(8), dp(8), dp(8));
        pathText.setBackgroundColor(Color.argb(60, 0, 0, 0));
        root.addView(pathText);

        statusText = new TextView(this);
        statusText.setTextSize(12);
        statusText.setPadding(dp(8), dp(4), dp(8), dp(12));
        root.addView(statusText);

        Button chooseFolder = new Button(this);
        chooseFolder.setText("Choose Game Data Folder");
        chooseFolder.setOnClickListener(v -> selectFolder());
        styleButton(chooseFolder, Color.rgb(0, 60, 140));
        root.addView(chooseFolder);

        // Renderer section
        TextView rendererLabel = new TextView(this);
        rendererLabel.setText("Renderer");
        rendererLabel.setTextSize(14);
        rendererLabel.setTextColor(Color.WHITE);
        rendererLabel.setPadding(0, dp(16), 0, dp(4));
        root.addView(rendererLabel);

        LinearLayout rendererRow = new LinearLayout(this);
        rendererRow.setOrientation(LinearLayout.HORIZONTAL);
        rendererRow.setGravity(Gravity.CENTER);
        vulkanButton = new Button(this);
        vulkanButton.setText("Vulkan");
        vulkanButton.setOnClickListener(v -> setRenderer("Vulkan"));
        styleButton(vulkanButton, Color.rgb(0, 90, 200));
        rendererRow.addView(vulkanButton);
        glButton = new Button(this);
        glButton.setText("OpenGL ES");
        glButton.setOnClickListener(v -> setRenderer("OpenGL"));
        styleButton(glButton, Color.rgb(0, 90, 200));
        rendererRow.addView(glButton);
        root.addView(rendererRow);

        if (!vulkanSupported) {
            vulkanButton.setEnabled(false);
            vulkanButton.setText("Vulkan (not supported)");
        }

        // FPS section
        TextView fpsLabel = new TextView(this);
        fpsLabel.setText("FPS limit");
        fpsLabel.setTextSize(14);
        fpsLabel.setTextColor(Color.WHITE);
        fpsLabel.setPadding(0, dp(16), 0, dp(4));
        root.addView(fpsLabel);

        LinearLayout fpsRow = new LinearLayout(this);
        fpsRow.setOrientation(LinearLayout.HORIZONTAL);
        fpsRow.setGravity(Gravity.CENTER);
        fps30Button = new Button(this);
        fps30Button.setText("30 FPS");
        fps30Button.setOnClickListener(v -> setFps(30));
        styleButton(fps30Button, Color.rgb(0, 90, 200));
        fpsRow.addView(fps30Button);
        fps60Button = new Button(this);
        fps60Button.setText("60 FPS");
        fps60Button.setOnClickListener(v -> setFps(60));
        styleButton(fps60Button, Color.rgb(0, 90, 200));
        fpsRow.addView(fps60Button);
        root.addView(fpsRow);

        // Optimization section
        TextView optimizeLabel = new TextView(this);
        optimizeLabel.setText("Actor optimization");
        optimizeLabel.setTextSize(14);
        optimizeLabel.setTextColor(Color.WHITE);
        optimizeLabel.setPadding(0, dp(16), 0, dp(4));
        root.addView(optimizeLabel);

        LinearLayout optimizeRow = new LinearLayout(this);
        optimizeRow.setOrientation(LinearLayout.HORIZONTAL);
        optimizeRow.setGravity(Gravity.CENTER);
        optimizeOnButton = new Button(this);
        optimizeOnButton.setText("On");
        optimizeOnButton.setOnClickListener(v -> setOptimize(true));
        styleButton(optimizeOnButton, Color.rgb(0, 90, 200));
        optimizeRow.addView(optimizeOnButton);
        optimizeOffButton = new Button(this);
        optimizeOffButton.setText("Off");
        optimizeOffButton.setOnClickListener(v -> setOptimize(false));
        styleButton(optimizeOffButton, Color.rgb(0, 90, 200));
        optimizeRow.addView(optimizeOffButton);
        root.addView(optimizeRow);

        // PLAY
        playButton = new Button(this);
        playButton.setText("PLAY");
        playButton.setTextSize(20);
        playButton.setTextColor(Color.WHITE);
        playButton.setOnClickListener(v -> play());
        styleButton(playButton, Color.rgb(0, 160, 80));
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pl.setMargins(0, dp(24), 0, 0);
        playButton.setLayoutParams(pl);
        root.addView(playButton);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);

        updateRendererButtons();
        updateFpsButtons();
        updateOptimizeButtons();
    }

    private void styleButton(Button b, int color) {
        int pad = dp(12);
        b.setPadding(pad * 2, pad, pad * 2, pad);
        b.setBackgroundColor(color);
        b.setTextColor(Color.WHITE);
    }

    private int dp(int value) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, value,
            getResources().getDisplayMetrics());
    }

    private void requestStorageIfNeeded() {
        if (Build.VERSION.SDK_INT >= 30) {
            if (!Environment.isExternalStorageManager()) {
                try {
                    Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                    intent.setData(Uri.parse("package:" + getPackageName()));
                    startActivity(intent);
                } catch (Exception e) {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    } catch (Exception ignored) {
                    }
                }
            }
        } else if (Build.VERSION.SDK_INT >= 23) {
            if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[] {
                    Manifest.permission.READ_EXTERNAL_STORAGE,
                    Manifest.permission.WRITE_EXTERNAL_STORAGE
                }, REQUEST_STORAGE_PERMISSION);
            }
        }
    }

    private boolean needsFolderPermission() {
        if (Build.VERSION.SDK_INT < 30) return false;
        return !Environment.isExternalStorageManager();
    }

    private void selectFolder() {
        if (needsFolderPermission()) {
            Toast.makeText(this, "Give All files access first, then pick the folder.",
                Toast.LENGTH_LONG).show();
            requestStorageIfNeeded();
            return;
        }
        try {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(intent, REQUEST_PICK_FOLDER);
        } catch (Exception e) {
            Toast.makeText(this, "No folder picker available.", Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_PICK_FOLDER) return;
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri uri = data.getData();
        String path = GameActivity.pathFromTreeUri(uri);
        if (path == null) {
            Toast.makeText(this, "Could not read that folder path.", Toast.LENGTH_LONG).show();
            return;
        }
        gameDir = path;
        // If the picked folder is a parent, look one level down for game data.
        if (!GameActivity.hasGameData(gameDir)) {
            File nested = findNestedGameFolder(new File(gameDir));
            if (nested != null) gameDir = nested.getAbsolutePath();
        }
        savePrefs();
        updateStatus();
    }

    private File findNestedGameFolder(File root) {
        File[] entries = root.listFiles();
        if (entries == null) return null;
        for (File entry : entries) {
            if (entry.isDirectory() && GameActivity.hasGameData(entry.getAbsolutePath()))
                return entry;
        }
        return null;
    }

    private void setRenderer(String value) {
        if ("Vulkan".equals(value) && !vulkanSupported) return;
        renderer = value;
        savePrefs();
        updateRendererButtons();
    }

    private void setFps(int value) {
        targetFps = value;
        savePrefs();
        updateFpsButtons();
    }

    private void savePrefs() {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putString(KEY_GAME_DIR, gameDir)
            .putString(KEY_RENDERER, renderer)
            .putInt(KEY_FPS, targetFps)
            .putBoolean(KEY_OPTIMIZE, optimize)
            .apply();
    }

    private void updateRendererButtons() {
        vulkanButton.setBackgroundColor("Vulkan".equals(renderer)
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
        glButton.setBackgroundColor("OpenGL".equals(renderer)
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
    }

    private void updateFpsButtons() {
        fps30Button.setBackgroundColor(targetFps == 30
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
        fps60Button.setBackgroundColor(targetFps == 60
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
    }

    private void setOptimize(boolean value) {
        optimize = value;
        savePrefs();
        updateOptimizeButtons();
    }

    private void updateOptimizeButtons() {
        optimizeOnButton.setBackgroundColor(optimize
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
        optimizeOffButton.setBackgroundColor(!optimize
            ? Color.rgb(0, 160, 80) : Color.rgb(0, 90, 200));
    }

    private void updateStatus() {
        pathText.setText(gameDir);
        List<String> missing = GameActivity.missingSubfolders(gameDir);
        boolean valid = missing.isEmpty() && GameActivity.hasGameData(gameDir);
        if (needsFolderPermission()) {
            statusText.setText("Status: needs All files access permission.");
            statusText.setTextColor(Color.rgb(255, 180, 100));
        } else if (valid) {
            statusText.setText("Status: valid game data found.");
            statusText.setTextColor(Color.rgb(120, 220, 120));
        } else if (!missing.isEmpty()) {
            statusText.setText("Status: missing " + join(missing)
                + ". Pick the folder that holds System, Maps, Textures, Sounds.");
            statusText.setTextColor(Color.rgb(255, 120, 120));
        } else {
            statusText.setText("Status: Enforcer.u not found in System. Pick the correct game data folder.");
            statusText.setTextColor(Color.rgb(255, 120, 120));
        }
        playButton.setEnabled(valid && !needsFolderPermission());
        playButton.setAlpha(playButton.isEnabled() ? 1f : 0.5f);
    }

    private String join(List<String> list) {
        StringBuilder text = new StringBuilder();
        for (int i = 0; i < list.size(); i++) {
            if (i > 0) text.append(", ");
            text.append(list.get(i));
        }
        return text.toString();
    }

    private void play() {
        if (needsFolderPermission() || !GameActivity.hasGameData(gameDir)) {
            Toast.makeText(this, "Pick a valid game data folder first.", Toast.LENGTH_LONG).show();
            return;
        }
        savePrefs();
        Intent intent = new Intent(this, GameActivity.class);
        intent.putExtra("gameDataPath", gameDir);
        intent.putExtra("renderer", renderer);
        intent.putExtra("targetFps", targetFps);
        intent.putExtra("optimize", optimize);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        startActivity(intent);
        finish();
    }
}
