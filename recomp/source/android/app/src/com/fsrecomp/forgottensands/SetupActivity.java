package com.fsrecomp.forgottensands;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.Icon;
import android.widget.ImageView;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Step 37: the app's start screen. With the game files there (files/game/default.xex) it shows Play / Settings / Quit
 * (controller: D-pad or stick + A, B = back). Otherwise it asks for the player's own disc image of the game (.iso,
 * picked with Android's file picker) and unpacks it into files/game - the same XDVDFS reading as the PC version's
 * iso_extract.cpp. No game files come with the app. Settings go to files/settings.toml (GameSettings).
 * Tests: "am start -n <pkg>/.SetupActivity --ez play true" starts the game straight away.
 */
public class SetupActivity extends Activity {
    private static final int PICK_ISO = 1;
    private static final int PICK_GPU_DRIVER = 2; // Step 38d
    private static final int SAND = 0xFFD8B060, PANEL = 0xFF2A2622;

    private TextView text;
    private ProgressBar bar;
    private File files, gameDir;
    private boolean inSettings;
    private volatile int lastPermille = -1;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        files = getExternalFilesDir(null);
        gameDir = new File(files, "game");
        // Step 38: an unpack that was cut off (app closed, phone asleep) leaves this marker: the half-made game folder
        // is not used (it gave a black screen); the player is asked for the disc image again.
        final File unpackMarker = new File(files, "unpack_incomplete");
        if (unpackMarker.isFile()) {
            deleteTree(gameDir);
            unpackMarker.delete();
        }
        final boolean haveGame = new File(gameDir, "default.xex").isFile();
        // the game already running (the player came back from the home screen): go straight back to it
        if (haveGame && (GameActivity.running || getIntent().getBooleanExtra("play", false))) {
            startGame();
            return;
        }
        if (haveGame) {
            showStart();
            return;
        }
        LinearLayout layout = column();
        text = label("", 20, Color.WHITE);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setVisibility(ProgressBar.INVISIBLE);
        layout.addView(text);
        layout.addView(bar, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        setContentView(layout);

        // a disc image already copied into the app's folder (for example with a PC over USB) is used as it is
        File[] list = files.listFiles();
        if (list != null)
            for (File f : list)
                if (f.isFile() && f.getName().toLowerCase().endsWith(".iso")) {
                    unpack(Uri.fromFile(f), f.getName());
                    return;
                }
        askForIso();
    }

    // ---------------------------------------------------------------- start screen and settings

    private LinearLayout column() {
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        layout.setBackgroundColor(Color.BLACK);
        layout.setPadding(96, 48, 96, 48);
        return layout;
    }

    private TextView label(String s, float size, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(size);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    private static GradientDrawable box(int fill, int stroke) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(14);
        if (stroke != 0) d.setStroke(4, stroke);
        return d;
    }

    private Button button(String s, View.OnClickListener click) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextSize(19);
        b.setPadding(40, 22, 40, 22);
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] { android.R.attr.state_selected }, box(SAND, 0));
        bg.addState(new int[] { android.R.attr.state_pressed }, box(SAND, 0));
        bg.addState(new int[] {}, box(PANEL, 0xFF4A443C));
        b.setBackground(bg);
        b.setTextColor(new ColorStateList(new int[][] { { android.R.attr.state_selected }, { android.R.attr.state_pressed }, {} },
            new int[] { Color.BLACK, Color.BLACK, Color.WHITE }));
        b.setStateListAnimator(null);
        // the controller's choice is drawn as "selected" (Android's focus is not shown in touch mode, which is how the
        // app starts), moved by dispatchKeyEvent; a tap still clicks right away
        b.setFocusable(false);
        b.setOnClickListener(click);
        menu.add(b);
        return b;
    }

    private final List<Button> menu = new ArrayList<>();
    private int sel;

    private void select(int i) {
        if (menu.isEmpty()) return;
        sel = (i + menu.size()) % menu.size();
        for (int j = 0; j < menu.size(); j++) menu.get(j).setSelected(j == sel);
        // Step 37v: keep the controller's choice in view when the list scrolls (Settings on a phone)
        final Button b = menu.get(sel);
        b.post(() -> b.requestRectangleOnScreen(new Rect(0, -40, b.getWidth(), b.getHeight() + 40), false));
    }

    private void newScreen() {
        menu.clear();
        sel = 0;
    }

    private void addButton(LinearLayout to, Button b, int width) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(width, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 10, 0, 10);
        to.addView(b, lp);
    }

    private void showStart() {
        inSettings = false;
        achScroll = null;
        newScreen();
        LinearLayout layout = column();
        // The game's own title image, read from the player's disc by the game at its first start (title_icon.png,
        // see XexWriteTitleImage) - nothing of the game ships with the app.
        Bitmap gameIcon = loadGameIcon();
        if (gameIcon != null) {
            ImageView iv = new ImageView(this);
            iv.setImageBitmap(gameIcon);
            iv.setPadding(0, 0, 0, 20);
            layout.addView(iv, new LinearLayout.LayoutParams(220, 240));
            offerHomeScreenIcon(gameIcon);
        }
        layout.addView(label("Forgotten Sands Recompiled", 30, SAND));
        TextView sub = label("Unofficial recompilation. Uses your own copy of the game.", 15, 0xFF9A9288);
        sub.setPadding(0, 6, 0, 36);
        layout.addView(sub);
        Button play = button("Play", v -> startGame());
        addButton(layout, play, 560);
        addButton(layout, button("Achievements", v -> showAchievements()), 560);
        addButton(layout, button("Settings", v -> showSettings()), 560);
        addButton(layout, button("Quit", v -> finish()), 560);
        setContentView(layout);
        select(menu.indexOf(play));
    }

    private Bitmap loadGameIcon() {
        File f = new File(files, "title_icon.png");
        if (!f.isFile()) return null;
        Bitmap b = BitmapFactory.decodeFile(f.getAbsolutePath());
        return b == null ? null : Bitmap.createScaledBitmap(b, 192, 192, true);
    }

    /** The game's picture on a dark sand-coloured plate, sized for an adaptive launcher icon (the launcher crops the
     *  outer third into its own shape). */
    private static Bitmap adaptiveIcon(Bitmap icon) {
        Bitmap out = Bitmap.createBitmap(288, 288, Bitmap.Config.ARGB_8888);
        android.graphics.Canvas c = new android.graphics.Canvas(out);
        android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG | android.graphics.Paint.FILTER_BITMAP_FLAG);
        p.setShader(new android.graphics.RadialGradient(144, 130, 190, 0xFF4A3524, 0xFF120E14, android.graphics.Shader.TileMode.CLAMP));
        c.drawRect(0, 0, 288, 288, p);
        p.setShader(null);
        c.drawBitmap(icon, null, new android.graphics.RectF(54, 54, 234, 234), p);
        return out;
    }

    /** Once: asks the launcher to add a home-screen icon with the game's own picture (the app's built-in icon cannot
     *  carry the game's art). The launcher shows its own "add to home screen" question. */
    private void offerHomeScreenIcon(Bitmap icon) {
        File asked = new File(files, "home_icon_offered");
        if (asked.exists()) return;
        // a personal build already has the game's icon as its own (assets/personal_build): nothing to offer
        try { getAssets().open("personal_build").close(); return; } catch (Exception ignored) { }
        try {
            asked.createNewFile();
            ShortcutManager sm = getSystemService(ShortcutManager.class);
            if (sm == null || !sm.isRequestPinShortcutSupported()) return;
            Intent launch = new Intent(this, SetupActivity.class).setAction(Intent.ACTION_MAIN);
            ShortcutInfo info = new ShortcutInfo.Builder(this, "play_game")
                .setShortLabel("Forgotten Sands")
                .setIcon(Icon.createWithAdaptiveBitmap(adaptiveIcon(icon)))
                .setIntent(launch)
                .build();
            sm.requestPinShortcut(info, null);
        } catch (Exception ignored) {
        }
    }

    /** One setting: its toml key, the values the screen offers and how they are shown. */
    private final class Option {
        final String key, title;
        final boolean quoted;
        final List<String> values = new ArrayList<>(), names = new ArrayList<>();
        int index;
        Button button;

        Option(String key, String title, boolean quoted, String fallback, String... valueNamePairs) {
            this.key = key; this.title = title; this.quoted = quoted;
            for (int i = 0; i + 1 < valueNamePairs.length; i += 2) { values.add(valueNamePairs[i]); names.add(valueNamePairs[i + 1]); }
            String now = settings.get(key, fallback);
            index = values.indexOf(now);
            if (index < 0) { values.add(0, now); names.add(0, now + " (from the settings file)"); index = 0; }
        }

        String text() { return title + ":   " + names.get(index); }

        void step(int d) {
            index = (index + d + values.size()) % values.size();
            String v = values.get(index);
            settings.set(key, quoted ? "\"" + v + "\"" : v);
            button.setText(text());
            if (settingsHelp != null) settingsHelp.setText(settingsHelpText());
        }
    }

    private GameSettings settings;
    private TextView settingsHelp;

    private String customDriverName() {
        GpuDriver.Info d = GpuDriver.installed(this);
        return d == null ? "Custom (choose a .zip below first)" : "Custom (experimental): " + d.name;
    }

    // The button that changes a setting (Android's BUTTON_A, the bottom face button), named as the chosen button
    // pictures name it: B on an Odin, A on an Xbox pad, Cross on a PlayStation pad.
    private String settingsHelpText() {
        String style = settings.get("button_style", "odin");
        String name = style.equals("xbox") ? "A" : style.equals("playstation") ? "Cross" : "B";
        return name + " or left / right changes a setting. Saved right away, used when the game starts.";
    }

    private void showSettings() {
        inSettings = true;
        achScroll = null;
        newScreen();
        settings = new GameSettings(new File(files, "settings.toml"));
        Rect screen = getWindowManager().getCurrentWindowMetrics().getBounds();
        int sw = Math.max(screen.width(), screen.height()), sh = Math.min(screen.width(), screen.height());
        Option[] options = {
            new Option("resolution", "Resolution", true, "auto",
                "auto", "Automatic, up to 1600x900 (steady 60)",
                sw + "x" + sh, "Screen size, " + sw + "x" + sh + " (sharpest, can dip below 60)",
                "1280x720", "1280x720 (fastest, like the console)"),
            new Option("fps_limit", "Frame rate", false, "60",
                "60", "60 fps (console rate)",
                "30", "30 fps (saves battery)",
                "120", "120 fps (if the device keeps up)",
                "0", "No limit"),
            new Option("antialiasing", "Smooth edges", true, "fxaa_extreme",
                "fxaa_extreme", "Best",
                "fxaa", "Fast",
                "off", "Off"),
            new Option("button_style", "Button pictures", true, "odin",
                "odin", "A right, B bottom, X top, Y left (AYN Odin)",
                "xbox", "A bottom, B right, X left, Y top (Xbox)",
                "playstation", "PlayStation symbols"),
            new Option("touch_controls", "Touch controls", true, "auto",
                "auto", "When no controller is used",
                "on", "Always",
                "off", "Off"),
            new Option("touch_camera_speed", "Touch camera speed", true, "normal",
                "normal", "Normal",
                "slow", "Slow",
                "fast", "Fast"),
            new Option("touch_camera_invert", "Touch camera invert", true, "off",
                "off", "Off",
                "vertical", "Up-down",
                "horizontal", "Left-right",
                "both", "Both"),
            new Option("vibration", "Vibration", false, "true",
                "true", "On",
                "false", "Off"),
            new Option("show_fps", "Show frame rate", false, "false",
                "false", "Off",
                "true", "On (top left corner)"),
            // Step 38d: a custom Vulkan driver (Mesa Turnip) for Adreno 6xx devices, see GpuDriver
            new Option("gpu_driver", "GPU driver", true, "system",
                "system", "System (the device's own)",
                "custom", customDriverName()),
        };
        LinearLayout layout = column();
        TextView head = label("Settings", 28, SAND);
        head.setPadding(0, 0, 0, 24);
        layout.addView(head);
        for (Option o : options) {
            final Option opt = o;
            o.button = button(o.text(), v -> opt.step(1));
            o.button.setTag(o);
            o.button.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
            addButton(layout, o.button, 1100);
        }
        Button pick = button(GpuDriver.installed(this) == null ? "Choose a custom GPU driver (.zip) ..." : "Replace the custom GPU driver (.zip) ...", v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, PICK_GPU_DRIVER);
        });
        pick.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        addButton(layout, pick, 1100);
        // Step 38f (the tester): clears only the achievements' unlock file (user/achievements/unlocked.txt), never a save
        Button reset = button("Reset achievements ...", v -> new AlertDialog.Builder(this)
            .setTitle("Reset achievements?")
            .setMessage("This clears all achievements. Your game saves are not touched.")
            .setPositiveButton("Reset", (d, w) -> {
                File dir = achievementsDir();
                new File(dir, "unlocked.txt").delete();
                new File(dir, "unlocked.txt.new").delete();
                android.widget.Toast.makeText(this, "Achievements cleared", android.widget.Toast.LENGTH_SHORT).show();
            })
            .setNegativeButton("Cancel", null)
            .show());
        reset.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        addButton(layout, reset, 1100);
        addButton(layout, button("Back", v -> showStart()), 1100);
        settingsHelp = label(settingsHelpText(), 14, 0xFF9A9288);
        settingsHelp.setPadding(0, 24, 0, 0);
        layout.addView(settingsHelp);
        // Step 37v (the tester, S26: "why no fps option"): the list is taller than a phone screen in landscape; centred and
        // not scrollable, its first and last options (Resolution, Frame rate ... Show frame rate) were cut off.
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(Color.BLACK);
        scroll.addView(layout, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        setContentView(scroll);
        select(0);
    }

    // ---------------------------------------------------------------- Step 38f: achievements

    private ScrollView achScroll; // the achievements list while it is shown (D-pad / stick up-down scrolls it)

    /** user/achievements: list.json + icons/ (written by the game at every start from the player's own default.xex)
     *  and unlocked.txt ("id TAB unix time" lines, written by the game when one is unlocked). */
    private File achievementsDir() {
        return new File(new File(files, "user"), "achievements");
    }

    private void showAchievements() {
        inSettings = true; // B / back returns to the start screen
        newScreen();
        File dir = achievementsDir();
        java.util.Map<Integer, Long> unlocked = new java.util.HashMap<>();
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(new File(dir, "unlocked.txt")))) {
            String line;
            while ((line = r.readLine()) != null) {
                String[] p = line.trim().split("\\s+");
                if (p.length >= 2) unlocked.put(Integer.parseInt(p[0]), Long.parseLong(p[1]));
            }
        } catch (Exception ignored) {
        }
        org.json.JSONArray list = null;
        try (FileInputStream in = new FileInputStream(new File(dir, "list.json"))) {
            byte[] data = new byte[(int) new File(dir, "list.json").length()];
            int n = 0;
            while (n < data.length) { int r = in.read(data, n, data.length - n); if (r < 0) break; n += r; }
            list = new org.json.JSONArray(new String(data, 0, n, java.nio.charset.StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }

        LinearLayout layout = column();
        layout.setGravity(Gravity.CENTER_HORIZONTAL);
        TextView head = label("Achievements", 28, SAND);
        layout.addView(head);
        Button back = button("Back", v -> showStart());
        if (list == null || list.length() == 0) {
            TextView t = label("The list appears after the game has been started once.", 17, Color.WHITE);
            t.setPadding(0, 40, 0, 40);
            layout.addView(t);
            addButton(layout, back, 560);
            setContentView(layout);
            select(0);
            return;
        }
        int total = 0, got = 0, gs = 0, gsGot = 0;
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        java.text.DateFormat date = java.text.DateFormat.getDateInstance(java.text.DateFormat.MEDIUM);
        for (int pass = 0; pass < 2; pass++) // unlocked ones first, then the rest, each in the game's order
            for (int i = 0; i < list.length(); i++) {
                org.json.JSONObject a = list.optJSONObject(i);
                if (a == null) continue;
                int id = a.optInt("id");
                Long when = unlocked.get(id);
                if ((pass == 0) != (when != null)) continue;
                int g = a.optInt("gamerscore");
                total++; gs += g;
                if (when != null) { got++; gsGot += g; }
                rows.addView(achievementRow(dir, a, when, g, date));
            }
        TextView sum = label(got + " of " + total + " unlocked   ·   " + gsGot + " of " + gs + " G", 16, 0xFFB8B0A4);
        sum.setPadding(0, 6, 0, 14);
        layout.addView(sum);
        addButton(layout, back, 560);
        Rect screen = getWindowManager().getCurrentWindowMetrics().getBounds();
        int width = Math.min(1200, Math.max(screen.width(), screen.height()) - 2 * 96);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(width, LinearLayout.LayoutParams.WRAP_CONTENT);
        rlp.topMargin = 14;
        layout.addView(rows, rlp);
        achScroll = new ScrollView(this);
        achScroll.setFillViewport(true);
        achScroll.setBackgroundColor(Color.BLACK);
        achScroll.addView(layout, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));
        setContentView(achScroll);
        menu.get(0).setSelected(true);
    }

    private View achievementRow(File dir, org.json.JSONObject a, Long when, int g, java.text.DateFormat date) {
        boolean open = when != null;
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(box(open ? 0xFF33291C : 0xFF1A1816, open ? 0xFF8A6A30 : 0));
        row.setPadding(16, 12, 24, 12);
        ImageView iv = new ImageView(this);
        String icon = a.optString("icon", "");
        Bitmap b = icon.isEmpty() || "null".equals(icon) ? null : BitmapFactory.decodeFile(new File(dir, icon).getAbsolutePath());
        if (b != null) iv.setImageBitmap(b);
        if (!open) {
            android.graphics.ColorMatrix m = new android.graphics.ColorMatrix();
            m.setSaturation(0);
            iv.setColorFilter(new android.graphics.ColorMatrixColorFilter(m));
            iv.setImageAlpha(110);
        }
        row.addView(iv, new LinearLayout.LayoutParams(96, 96));
        LinearLayout texts = new LinearLayout(this);
        texts.setOrientation(LinearLayout.VERTICAL);
        texts.setPadding(24, 0, 16, 0);
        boolean secret = a.optBoolean("secret") && !open;
        TextView name = new TextView(this);
        name.setText(secret ? "Secret achievement" : a.optString("name"));
        name.setTextColor(open ? SAND : 0xFFE0DAD0);
        name.setTextSize(17);
        TextView desc = new TextView(this);
        String d = secret ? "Keep playing to find out." : a.optString("description");
        if (open) d += "\nUnlocked " + date.format(new java.util.Date(when * 1000));
        desc.setText(d);
        desc.setTextColor(open ? 0xFFD8D0C4 : 0xFF8A847C);
        desc.setTextSize(14);
        texts.addView(name);
        texts.addView(desc);
        row.addView(texts, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        TextView gt = new TextView(this);
        gt.setText(g + " G");
        gt.setTextColor(open ? SAND : 0xFF8A847C);
        gt.setTextSize(17);
        row.addView(gt);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 6, 0, 6);
        row.setLayoutParams(lp);
        return row;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        View f = menu.isEmpty() ? null : menu.get(sel);
        int k = e.getKeyCode();
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        // the achievements list: up / down scrolls it (A = Back, B = back)
        if (achScroll != null && (k == KeyEvent.KEYCODE_DPAD_UP || k == KeyEvent.KEYCODE_DPAD_DOWN)) {
            if (down) achScroll.smoothScrollBy(0, k == KeyEvent.KEYCODE_DPAD_DOWN ? 260 : -260);
            return true;
        }
        if (k == KeyEvent.KEYCODE_BUTTON_A) {
            if (down && e.getRepeatCount() == 0 && f != null) f.performClick();
            return true;
        }
        if (k == KeyEvent.KEYCODE_BUTTON_B) {
            if (!down || e.getRepeatCount() != 0) return true;
            onBackPressed();
            return true;
        }
        if (k == KeyEvent.KEYCODE_DPAD_UP || k == KeyEvent.KEYCODE_DPAD_DOWN) {
            if (down && f != null) select(sel + (k == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : -1));
            if (f != null) return true;
        }
        if (k == KeyEvent.KEYCODE_DPAD_CENTER || k == KeyEvent.KEYCODE_ENTER) {
            if (down && e.getRepeatCount() == 0 && f != null) f.performClick();
            if (f != null) return true;
        }
        if ((k == KeyEvent.KEYCODE_DPAD_LEFT || k == KeyEvent.KEYCODE_DPAD_RIGHT) && f != null && f.getTag() instanceof Option) {
            if (down) ((Option) f.getTag()).step(k == KeyEvent.KEYCODE_DPAD_RIGHT ? 1 : -1);
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    @Override
    public void onBackPressed() {
        if (inSettings) showStart();
        else finish();
    }

    // ---------------------------------------------------------------- first start: the player's disc image

    private void askForIso() {
        text.setText("Forgotten Sands Recompiled\n\nChoose your own disc image of\nPrince of Persia: The Forgotten Sands (Xbox 360, .iso).\nIt is unpacked once into the app's folder (about 5 GB).");
        new AlertDialog.Builder(this)
            .setTitle("Game files needed")
            .setMessage("No game files are included. Choose your own disc image (.iso) of the Xbox 360 game.")
            .setCancelable(false)
            .setPositiveButton("Choose .iso", (d, w) -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                startActivityForResult(i, PICK_ISO);
            })
            .setNegativeButton("Quit", (d, w) -> finish())
            .show();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PICK_GPU_DRIVER) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) { showSettings(); return; }
            final Uri uri = data.getData();
            new Thread(() -> {
                String name = null, error = null;
                try { name = GpuDriver.install(this, uri); } catch (Exception e) { error = e.getMessage(); }
                final String n = name, err = error;
                runOnUiThread(() -> {
                    if (err == null) {
                        new GameSettings(new File(files, "settings.toml")).set("gpu_driver", "\"custom\"");
                        new AlertDialog.Builder(this).setTitle("Custom GPU driver installed")
                            .setMessage(n + "\n\nThe game uses it from the next start (Settings > GPU driver > System switches back). If it does not work, the game says so and uses the device's own driver.")
                            .setPositiveButton("OK", (d, w) -> showSettings()).show();
                    } else {
                        new AlertDialog.Builder(this).setTitle("This is not a GPU driver package")
                            .setMessage(err).setPositiveButton("OK", (d, w) -> showSettings()).show();
                    }
                });
            }).start();
            return;
        }
        if (requestCode != PICK_ISO)
            return;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            askForIso();
            return;
        }
        unpack(data.getData(), data.getData().getLastPathSegment());
    }

    private static void deleteTree(File f) {
        File[] children = f.listFiles();
        if (children != null)
            for (File c : children)
                deleteTree(c);
        f.delete();
    }

    private void unpack(Uri uri, String name) {
        text.setText("Unpacking " + name + " ...");
        bar.setVisibility(ProgressBar.VISIBLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); // Step 38: the screen stays on while unpacking
        final File unpackMarker = new File(files, "unpack_incomplete");
        try { unpackMarker.createNewFile(); } catch (Exception ignored) {}
        new Thread(() -> {
            String error = null;
            try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                 FileInputStream in = new FileInputStream(pfd.getFileDescriptor())) {
                IsoUnpacker.unpack(in.getChannel(), gameDir, (done, total) -> {
                    final int permille = total > 0 ? (int) (done * 1000 / total) : 0;
                    if (permille != lastPermille) {
                        lastPermille = permille;
                        runOnUiThread(() -> { bar.setProgress(permille); text.setText("Unpacking your disc image ... " + permille / 10 + "%"); });
                    }
                });
            } catch (Exception e) {
                error = e.getMessage();
            }
            final String err = error;
            if (err == null)
                unpackMarker.delete();
            runOnUiThread(() -> {
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (err == null && new File(gameDir, "default.xex").isFile()) {
                    showStart();
                } else {
                    new AlertDialog.Builder(this)
                        .setTitle("The disc image could not be unpacked")
                        .setMessage(err != null ? err : "It has no default.xex - is it the Xbox 360 game disc?")
                        .setPositiveButton("Choose another", (d, w) -> askForIso())
                        .setNegativeButton("Quit", (d, w) -> finish())
                        .show();
                }
            });
        }).start();
    }

    private void startGame() {
        startActivity(new Intent(this, GameActivity.class));
        finish();
    }
}
