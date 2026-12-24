// What the app does in Android's own widgets, called from its native code on the main thread (android/app_android.c): the settings panel, the frame rate
// line, dialogs, the progress of the first start, the system bars.
package io.github.iceorange_dev.dm;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Rect;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.LinearLayout;
import android.widget.PopupWindow;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

public final class Shell {
    private Shell() {}
    static native void settingsChanged();
    static native String perfLine();

    private static final Handler main = new Handler(Looper.getMainLooper());
    private static Activity act;
    private static Path file;   // the settings: NAME=value a line, as env.txt (android/settings.c)

    static void start(Activity a, String settings) { act = a; file = Paths.get(settings); }
    static String apk() { return act.getPackageCodePath(); }
    static String language() { return act.getResources().getConfiguration().getLocales().get(0).toLanguageTag(); }
    static int screen(boolean width) { Rect r = act.getWindowManager().getMaximumWindowMetrics().getBounds(); return width ? r.width() : r.height(); }
    static void hideBars() {   // a swipe from the edge shows them for a while
        WindowInsetsController c = act.getWindow().getInsetsController();
        if (c == null) return;
        c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        c.hide(WindowInsets.Type.systemBars());
    }
    static void dialog(String title, String text) { new AlertDialog.Builder(act).setTitle(title).setMessage(text).setPositiveButton("OK", null).show(); }

    // ---------- The settings panel ----------
    private static Map<String, String> load() {
        Map<String, String> m = new TreeMap<>();
        try {
            for (String line : Files.readAllLines(file)) { int eq = line.indexOf('='); if (eq > 0) m.put(line.substring(0, eq), line.substring(eq + 1)); }
        } catch (IOException e) { /* none written yet: the defaults */ }
        return m;
    }
    private static void set(String key, String value) {   // "": the default
        Map<String, String> m = load();
        if (value.isEmpty()) m.remove(key); else m.put(key, value);
        List<String> lines = new ArrayList<>();
        m.forEach((k, v) -> lines.add(k + "=" + v));
        Path tmp = file.resolveSibling("settings.tmp");
        try { Files.write(tmp, lines); Files.move(tmp, file, StandardCopyOption.REPLACE_EXISTING); } catch (IOException e) { dialog("Settings not saved", e.toString()); }
        settingsChanged();
    }
    private static int dp(int v) { return Math.round(v * act.getResources().getDisplayMetrics().density); }
    private static LinearLayout column() {
        LinearLayout c = new LinearLayout(act); c.setOrientation(LinearLayout.VERTICAL); c.setPadding(dp(24), dp(8), dp(24), dp(8));
        return c;
    }
    private static TextView text(String s) { TextView t = new TextView(act); t.setText(s); return t; }
    private static void choice(LinearLayout to, String title, String key, String[] names, String[] values) {   // the first value is the default
        RadioGroup g = new RadioGroup(act); g.setOrientation(RadioGroup.HORIZONTAL);
        String now = load().getOrDefault(key, values[0]);
        for (int i = 0; i < names.length; i++) {
            RadioButton b = new RadioButton(act); String value = i == 0 ? "" : values[i];
            b.setText(names[i]); b.setId(View.generateViewId()); g.addView(b); b.setChecked(values[i].equals(now));
            b.setOnCheckedChangeListener((view, on) -> { if (on) set(key, value); });
        }
        to.addView(text(title)); to.addView(g);
    }
    private static void toggle(LinearLayout to, String title, String key, boolean normally) {
        Switch s = new Switch(act); s.setText(title); s.setPadding(0, dp(8), 0, dp(8));
        s.setChecked(!load().getOrDefault(key, normally ? "1" : "0").equals("0"));
        s.setOnCheckedChangeListener((view, on) -> set(key, on == normally ? "" : on ? "1" : "0"));
        to.addView(s);
    }
    static void panel() {
        LinearLayout c = column(); ScrollView scroll = new ScrollView(act); scroll.addView(c);
        choice(c, "Frame rate", "DM_FPS", new String[] {"60", "30"}, new String[] {"60", "30"});
        toggle(c, "Hold 30 fps when hot", "DM_HOT_HOLD", true);
        choice(c, "Render resolution (next launch)", "DM_RENDER_HEIGHT", new String[] {"Game", "Native", "900", "720", "540"}, new String[] {"", "native", "900", "720", "540"});
        toggle(c, "Show frame rate", "DM_PERF_LINE", false);
        new AlertDialog.Builder(act).setTitle("Settings").setView(scroll).setPositiveButton("Done", null).show();
    }

    // ---------- The frame rate line: a window of its own that takes no touches ----------
    private static PopupWindow perf;
    static void showPerf(boolean on) {
        if (perf != null) { perf.dismiss(); perf = null; }
        if (on) act.getWindow().getDecorView().post(Shell::openPerf);
    }
    private static void openPerf() {
        if (perf != null) return;
        TextView t = text(""); t.setTextColor(Color.WHITE); t.setBackgroundColor(0x99000000); t.setPadding(dp(6), dp(2), dp(6), dp(2));
        PopupWindow w = new PopupWindow(t, ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, false);
        w.setTouchable(false);
        try { w.showAtLocation(act.getWindow().getDecorView(), Gravity.TOP | Gravity.END, dp(8), dp(8)); }
        catch (RuntimeException e) { main.postDelayed(Shell::openPerf, 500); return; }   // the app's window is not shown yet
        perf = w; tick(w, t);
    }
    private static void tick(PopupWindow w, TextView t) {
        if (perf != w) return;
        t.setText(perfLine()); main.postDelayed(() -> tick(w, t), 500);
    }

    // ---------- The first start's copy ----------
    private static AlertDialog copying;
    private static ProgressBar bar;
    static void progress(int permille) {   // 1000: done
        if (copying == null) {
            bar = new ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal); bar.setMax(1000);
            LinearLayout c = column(); c.addView(text("Copying the game's data out of the app (first start)...")); c.addView(bar);
            copying = new AlertDialog.Builder(act).setTitle("Preparing the game").setView(c).setCancelable(false).show();
        }
        bar.setProgress(permille);
        if (permille >= 1000) { copying.dismiss(); copying = null; }
    }
}
