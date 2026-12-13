// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later
package org.scarletnx.amberlith;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Log;
import android.util.TypedValue;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;
import org.json.JSONObject;

/**
 * The launcher activity:
 * - Automated / headless launches (with string extra "mode", or under ScarletNX's headless Android layer) run the
 *   probe once per process and finish when the run ends, preserving full compatibility with run-adb.sh and
 *   run-scarletnx.sh. Passing --es mode gpu-probe runs only the fast Adreno + Mali probes.
 * - Interactive launcher launches (no "mode" extra on a device) show a native dark UI where anyone can tap
 *   "Run GPU Probe" (Adreno + Mali in a few seconds), "Run Full Quick", view live results, copy a summary, or
 *   share/save report.jsonl without needing adb.
 */
public final class ProbeActivity extends Activity {
    private static final AtomicBoolean headlessStarted = new AtomicBoolean();
    // Unified Amberlith YoRHa palette matching source/ui.c.
    private static final int BG_DARK = 0xFFDAD6BE;
    private static final int CARD_DARK = 0xFFCFCCB4;
    private static final int LOG_BG = 0xFF141416;
    private static final int TEXT_PRIMARY = 0xFF45413A;
    private static final int TEXT_MUTED = 0xFF6F6B5D;
    private static final int TEXT_ON_DARK = 0xFFE6E4DC;
    private static final int ACCENT_BLUE = 0xFF8A6A2A;
    private static final int ACCENT_GREEN = 0xFF4A7040;
    private static final int ACCENT_RED = 0xFFA5473C;
    private static final int BTN_SLATE = 0xFF45413A;
    private static final int BTN_BOTH = 0xFF5D574B;
    private static final int BTN_DISABLED = 0xFFB4B09C;

    private static final int MODE_COSTS = 0;
    private static final int MODE_BENCHMARKS = 1;
    private static final int MODE_BOTH = 2;

    private final AtomicBoolean running = new AtomicBoolean();
    private Env env;
    private File amberlithFolder;
    private File lastReportFile;
    private String lastSummaryText = "";
    private String quickGpuLine = "";

    private TextView gpuHeaderView;
    private TextView statusBanner;
    private TextView logView;
    private ScrollView logScroll;
    private Button btnGpuProbe;
    private Button btnFullQuick;
    private Button btnBoth;
    private Button btnShare;
    private Button btnCopy;

    private final StringBuilder uiLog = new StringBuilder();
    private final List<String> summaryNotes = new ArrayList<>();
    private final List<String> summaryCases = new ArrayList<>();
    private int livePassed;
    private int liveFailed;
    private int liveSkipped;
    private int liveCrashed;
    private long runStartMs;
    private boolean pendingFlush;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        File files = getExternalFilesDir(null);
        String words = getIntent() != null ? getIntent().getStringExtra("mode") : null;
        File folder = files != null ? new File(files, "amberlith") : null;

        if (words != null || (folder != null && isScarletnxHeadless(folder))) {
            runHeadless(files, folder, words);
            return;
        }
        setupInteractiveUi(files, folder);
    }

    @Override protected void onDestroy() {
        Engine.setLogListener(null);
        super.onDestroy();
    }

    private static boolean isScarletnxHeadless(File folder) {
        String brand = (Build.MANUFACTURER + " " + Build.BRAND + " " + Build.FINGERPRINT).toLowerCase(Locale.ROOT);
        if (brand.contains("scarletnx")) return true;
        File mode = new File(folder, "mode");
        if (!mode.isFile()) return false;
        try {
            String text = readSmallText(mode, 4096).toLowerCase(Locale.ROOT);
            return text.contains("machine=scarletnx-android");
        } catch (IOException e) {
            return false;
        }
    }

    private static String deviceDescription() {
        return Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE + " (API "
            + Build.VERSION.SDK_INT + "), ABIs " + Arrays.toString(Build.SUPPORTED_ABIS);
    }

    @SuppressWarnings("deprecation")
    private float displayRefreshHz() {
        try {
            Display d = Build.VERSION.SDK_INT >= 30 ? getDisplay() : null;
            if (d == null) {
                WindowManager wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
                if (wm != null) d = wm.getDefaultDisplay();
            }
            return d != null ? d.getRefreshRate() : 0f;
        } catch (Throwable ignored) {
            return 0f;
        }
    }

    /* ---- Headless / automated launch (run-adb.sh, run-scarletnx.sh, adb am start --es mode) ---- */

    private void runHeadless(File files, File folder, String words) {
        FrameLayout root = new FrameLayout(this);
        TextView status = new TextView(this);
        status.setText(R.string.running);
        root.addView(status);
        setContentView(root);
        // a run per process: an activity made again (a rotation) leaves the running one alone
        if (!headlessStarted.compareAndSet(false, true)) return;
        Env runEnv = new Env(this, root);
        if (files == null || folder == null) {
            // the one folder adb and the layer both read: without it a report would go where nobody looks for it
            Log.e("amberlith", "the run did not start: getExternalFilesDir(null) is null, no external storage");
            status.setText(R.string.no_storage);
            return;
        }
        String probe = folder.getPath();
        boolean fastGpuProbe = words != null && words.trim().equalsIgnoreCase("gpu-probe");
        boolean fastCostProbe = words != null && words.trim().equalsIgnoreCase("cost-probe");
        if (words != null && !fastGpuProbe && !fastCostProbe) {
            File mode = new File(folder, "mode");
            try {
                if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("cannot make " + folder);
                try (FileOutputStream out = new FileOutputStream(mode)) {
                    out.write((words + "\n").getBytes(StandardCharsets.UTF_8));
                }
            } catch (IOException e) {
                // the words asked for are not the ones a run would read: no run rather than another one
                Log.e("amberlith", "the run did not start: the mode \"" + words + "\" was not written to " + mode + ": "
                    + Outcome.describe(e));
                status.setText(R.string.no_mode);
                return;
            }
        }
        float refreshHz = displayRefreshHz();
        new Thread(() -> {
            try {
                Engine.setDisplayRefreshHz(refreshHz);
                String device = deviceDescription();
                int failed = fastCostProbe
                    ? Engine.runCostProbe(runEnv, probe, getCacheDir().getPath(), device)
                    : (fastGpuProbe
                        ? Engine.runGpuProbe(runEnv, probe, getCacheDir().getPath(), device)
                        : Engine.run(runEnv, probe, getCacheDir().getPath(), device));
                runOnUiThread(() -> status.setText(getString(R.string.done, failed)));
            } catch (Throwable t) {
                Log.e("amberlith", "the run stopped: " + Outcome.describe(t), t);
            } finally {
                runOnUiThread(this::finish);
            }
        }, "amberlith").start();
    }

    /* ---- Interactive Android UI ---- */

    private int dp(int v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private GradientDrawable roundedBox(int color, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(radiusDp));
        return d;
    }

    private Button makeButton(String label, int color) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(TEXT_ON_DARK);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(roundedBox(color, 8));
        b.setPadding(dp(12), dp(12), dp(12), dp(12));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        lp.setMargins(dp(4), dp(4), dp(4), dp(4));
        b.setLayoutParams(lp);
        return b;
    }

    private void setButtonEnabled(Button b, boolean enabled, int activeColor) {
        b.setEnabled(enabled);
        b.setBackground(roundedBox(enabled ? activeColor : BTN_DISABLED, 8));
        b.setTextColor(enabled ? TEXT_ON_DARK : TEXT_MUTED);
    }

    @SuppressWarnings("deprecation")
    private void styleWindow() {
        Window w = getWindow();
        if (w != null) {
            w.setStatusBarColor(TEXT_PRIMARY);
            w.setNavigationBarColor(TEXT_PRIMARY);
        }
    }

    private void setupInteractiveUi(File files, File folder) {
        styleWindow();
        amberlithFolder = folder;

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(BG_DARK);

        LinearLayout container = new LinearLayout(this);
        container.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(14);
        container.setPadding(pad, pad, pad, pad);
        root.addView(container, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Respect system bars (edge-to-edge on Android 15/16)
        container.setOnApplyWindowInsetsListener((v, insets) -> {
            int top = insets.getSystemWindowInsetTop();
            int bottom = insets.getSystemWindowInsetBottom();
            int left = insets.getSystemWindowInsetLeft();
            int right = insets.getSystemWindowInsetRight();
            v.setPadding(pad + left, pad + top, pad + right, pad + bottom);
            return insets;
        });

        // Header card
        LinearLayout headerCard = new LinearLayout(this);
        headerCard.setOrientation(LinearLayout.VERTICAL);
        headerCard.setBackground(roundedBox(CARD_DARK, 12));
        headerCard.setPadding(dp(14), dp(12), dp(14), dp(12));
        LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cardLp.bottomMargin = dp(10);
        container.addView(headerCard, cardLp);

        TextView title = new TextView(this);
        title.setText("AMBERLITH  /  ANDROID");
        title.setTextColor(TEXT_PRIMARY);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19);
        title.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        headerCard.addView(title);

        TextView deviceLine = new TextView(this);
        deviceLine.setText(Build.MANUFACTURER + " " + Build.MODEL + "  •  Android "
            + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")");
        deviceLine.setTextColor(TEXT_MUTED);
        deviceLine.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        deviceLine.setPadding(0, dp(3), 0, dp(2));
        headerCard.addView(deviceLine);

        gpuHeaderView = new TextView(this);
        gpuHeaderView.setText("Detecting GPU...");
        gpuHeaderView.setTextColor(ACCENT_BLUE);
        gpuHeaderView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        gpuHeaderView.setTypeface(Typeface.MONOSPACE);
        gpuHeaderView.setPadding(0, dp(4), 0, 0);
        headerCard.addView(gpuHeaderView);

        // Two large primary launch choices: Measure Costs | Benchmarks & Tests
        LinearLayout row1 = new LinearLayout(this);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        btnGpuProbe = makeButton("Measure Costs\nClean-room probes", ACCENT_BLUE);
        btnFullQuick = makeButton("Benchmarks & Tests\nFull conformance", BTN_SLATE);
        btnGpuProbe.setMinHeight(dp(64));
        btnFullQuick.setMinHeight(dp(64));
        row1.addView(btnGpuProbe);
        row1.addView(btnFullQuick);
        container.addView(row1);

        // Both: clean-room cost probes first while cold, then benchmarks & tests
        btnBoth = new Button(this);
        btnBoth.setText("Both — Measure Costs First, Then Benchmarks & Tests");
        btnBoth.setAllCaps(false);
        btnBoth.setTextColor(TEXT_ON_DARK);
        btnBoth.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        btnBoth.setTypeface(Typeface.DEFAULT_BOLD);
        btnBoth.setBackground(roundedBox(BTN_BOTH, 8));
        btnBoth.setPadding(dp(12), dp(10), dp(12), dp(10));
        LinearLayout.LayoutParams bothLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bothLp.setMargins(dp(4), dp(4), dp(4), dp(4));
        btnBoth.setLayoutParams(bothLp);
        container.addView(btnBoth);

        // Action buttons row 2
        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        btnShare = makeButton("Share / Save Report", ACCENT_GREEN);
        btnCopy = makeButton("Copy Summary", BTN_SLATE);
        setButtonEnabled(btnShare, false, ACCENT_GREEN);
        setButtonEnabled(btnCopy, false, BTN_SLATE);
        row2.addView(btnShare);
        row2.addView(btnCopy);
        LinearLayout.LayoutParams row2Lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        row2Lp.bottomMargin = dp(8);
        container.addView(row2, row2Lp);

        // Status banner
        statusBanner = new TextView(this);
        statusBanner.setBackground(roundedBox(CARD_DARK, 8));
        statusBanner.setPadding(dp(12), dp(9), dp(12), dp(9));
        statusBanner.setTextColor(TEXT_PRIMARY);
        statusBanner.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        statusBanner.setTypeface(Typeface.DEFAULT_BOLD);
        statusBanner.setGravity(Gravity.CENTER_VERTICAL);
        statusBanner.setText(files == null
            ? getString(R.string.no_storage)
            : "Ready — choose Measure Costs, Benchmarks & Tests, or Both");
        LinearLayout.LayoutParams bannerLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bannerLp.bottomMargin = dp(8);
        container.addView(statusBanner, bannerLp);

        // Live scrolling monospace log (dark YoRHa run palette)
        logScroll = new ScrollView(this);
        logScroll.setBackground(roundedBox(LOG_BG, 8));
        logScroll.setPadding(dp(10), dp(8), dp(10), dp(8));
        logView = new TextView(this);
        logView.setTextColor(TEXT_ON_DARK);
        logView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextIsSelectable(true);
        logView.setText("Measure Costs: clean-room hardware/GPU probes (skips judge, audio & demos,\n"
            + "with UI redraws quieted during measurement).\n\n"
            + "Benchmarks & Tests: full conformance and benchmark suite.\n"
            + "Both: runs clean-room cost probes first while cold, then benchmarks.\n");
        logScroll.addView(logView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        container.addView(logScroll, scrollLp);

        // Brief unified YoRHa bootsplash overlay (tap anywhere to skip, auto-dismisses in 1.6s)
        LinearLayout splash = new LinearLayout(this);
        splash.setOrientation(LinearLayout.VERTICAL);
        splash.setGravity(Gravity.CENTER);
        splash.setBackgroundColor(BG_DARK);
        splash.setPadding(dp(24), dp(24), dp(24), dp(24));
        ImageView emblem = new ImageView(this);
        emblem.setImageResource(R.mipmap.ic_launcher);
        LinearLayout.LayoutParams emblemLp = new LinearLayout.LayoutParams(dp(112), dp(112));
        emblemLp.bottomMargin = dp(14);
        emblem.setLayoutParams(emblemLp);
        splash.addView(emblem);
        TextView wordmark = new TextView(this);
        wordmark.setText("AMBERLITH");
        wordmark.setTextColor(TEXT_PRIMARY);
        wordmark.setTextSize(TypedValue.COMPLEX_UNIT_SP, 30);
        wordmark.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        wordmark.setGravity(Gravity.CENTER);
        splash.addView(wordmark);
        TextView splashSub = new TextView(this);
        splashSub.setText("Android  •  Hardware & Conformance Probe");
        splashSub.setTextColor(TEXT_MUTED);
        splashSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        splashSub.setTypeface(Typeface.MONOSPACE);
        splashSub.setPadding(0, dp(8), 0, dp(24));
        splashSub.setGravity(Gravity.CENTER);
        splash.addView(splashSub);
        TextView splashHint = new TextView(this);
        splashHint.setText("Tap anywhere to continue");
        splashHint.setTextColor(TEXT_MUTED);
        splashHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        splashHint.setGravity(Gravity.CENTER);
        splash.addView(splashHint);
        root.addView(splash, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        Runnable dismissSplash = () -> {
            if (splash.getParent() != null) {
                root.removeView(splash);
            }
        };
        splash.setOnClickListener(v -> dismissSplash.run());
        splash.postDelayed(dismissSplash, 1600L);

        setContentView(root);
        env = new Env(this, root);

        if (files == null || folder == null) {
            setButtonEnabled(btnGpuProbe, false, ACCENT_BLUE);
            setButtonEnabled(btnFullQuick, false, BTN_SLATE);
            setButtonEnabled(btnBoth, false, BTN_BOTH);
            return;
        }

        btnGpuProbe.setOnClickListener(v -> startInteractiveRun(MODE_COSTS));
        btnFullQuick.setOnClickListener(v -> startInteractiveRun(MODE_BENCHMARKS));
        btnBoth.setOnClickListener(v -> startInteractiveRun(MODE_BOTH));
        btnShare.setOnClickListener(v -> shareAndSaveReport());
        btnCopy.setOnClickListener(v -> copySummaryToClipboard());

        // Check for an existing report from a previous run
        File existing = resolveLatestReport(folder);
        if (existing != null && existing.isFile()) {
            lastReportFile = existing;
            setButtonEnabled(btnShare, true, ACCENT_GREEN);
        }

        // Query quick GPU identity off the UI thread so startup stays instant
        new Thread(() -> {
            try {
                // Force libamberlith.so load via Engine class initialization
                Engine.setLogListener(null);
                String raw = NativeLib.gpuQuickInfo();
                Map<String, String> kv = parseKv(raw);
                String family = kv.getOrDefault("family", "Unknown");
                String vkName = kv.getOrDefault("vk_name", "unavailable");
                String vkApi = kv.getOrDefault("vk_api", "none");
                String soc = kv.getOrDefault("soc", "none");
                if ("none".equals(soc)) soc = kv.getOrDefault("platform", "unknown");
                String kgsl = kv.getOrDefault("kgsl", "absent");
                String mali = kv.getOrDefault("mali0", "absent");
                String devNode = !"absent".equals(kgsl) ? ("kgsl=" + kgsl)
                    : (!"absent".equals(mali) ? ("mali0=" + mali) : "no /dev/kgsl or /dev/mali0");
                String header = family + "  •  " + vkName + "\nSoC: " + soc + "  •  Vulkan " + vkApi + "  •  " + devNode;
                quickGpuLine = header.replace('\n', ' ');
                runOnUiThread(() -> gpuHeaderView.setText(header));
            } catch (Throwable t) {
                Log.w("amberlith", "gpuQuickInfo failed: " + Outcome.describe(t));
                runOnUiThread(() -> gpuHeaderView.setText("GPU probe ready (tap Run GPU Probe)"));
            }
        }, "amberlith-gpu-header").start();
    }

    private void startInteractiveRun(int runMode) {
        if (!running.compareAndSet(false, true)) return;
        final boolean costOnly = (runMode == MODE_COSTS);
        final boolean both = (runMode == MODE_BOTH);
        synchronized (uiLog) {
            uiLog.setLength(0);
            summaryNotes.clear();
            summaryCases.clear();
            livePassed = 0;
            liveFailed = 0;
            liveSkipped = 0;
            liveCrashed = 0;
            pendingFlush = false;
        }
        runStartMs = System.currentTimeMillis();
        setButtonEnabled(btnGpuProbe, false, ACCENT_BLUE);
        setButtonEnabled(btnFullQuick, false, BTN_SLATE);
        setButtonEnabled(btnBoth, false, BTN_BOTH);
        setButtonEnabled(btnShare, false, ACCENT_GREEN);
        setButtonEnabled(btnCopy, false, BTN_SLATE);
        statusBanner.setBackground(roundedBox(TEXT_PRIMARY, 8));
        statusBanner.setTextColor(TEXT_ON_DARK);
        statusBanner.setText(costOnly
            ? "Measuring hardware costs (clean-room, UI quiet)..."
            : both
                ? "Running Both: clean-room cost probes first, then benchmarks..."
                : "Running Benchmarks & Tests...");
        logView.setText(costOnly
            ? "Clean-room hardware cost probe active (UI redraws quieted until complete)...\n"
            : both
                ? "Phase 1: clean-room hardware cost probes (UI quiet)...\n"
                : "Starting Benchmarks & Tests...\n");

        float refreshHz = displayRefreshHz();
        new Thread(() -> {
            // In clean-room cost-only mode, buffer log lines without scheduling UI redraws until
            // measurement finishes and flushes report.jsonl.
            Engine.setLogListener(line -> handleLiveLine(line, costOnly, costOnly));
            int failed = -1;
            Throwable error = null;
            try {
                Engine.setDisplayRefreshHz(refreshHz);
                if (costOnly) {
                    failed = Engine.runCostProbe(env, amberlithFolder.getPath(), getCacheDir().getPath(),
                        deviceDescription());
                } else {
                    if (!amberlithFolder.isDirectory() && !amberlithFolder.mkdirs()) {
                        throw new IOException("cannot make " + amberlithFolder);
                    }
                    File mode = new File(amberlithFolder, "mode");
                    try (FileOutputStream out = new FileOutputStream(mode)) {
                        String words = both ? "quick costboth\n" : "quick\n";
                        out.write(words.getBytes(StandardCharsets.UTF_8));
                    }
                    failed = Engine.run(env, amberlithFolder.getPath(), getCacheDir().getPath(),
                        deviceDescription());
                }
            } catch (Throwable t) {
                error = t;
                Log.e("amberlith", "interactive run stopped: " + Outcome.describe(t), t);
            } finally {
                Engine.setLogListener(null);
            }
            long elapsedMs = System.currentTimeMillis() - runStartMs;
            File report = resolveLatestReport(amberlithFolder);
            String summary = buildSummaryText(costOnly, elapsedMs, report);
            int finalFailed = failed;
            Throwable finalError = error;
            runOnUiThread(() -> {
                running.set(false);
                lastReportFile = report;
                lastSummaryText = summary;
                flushUiLogNow();
                setButtonEnabled(btnGpuProbe, true, ACCENT_BLUE);
                setButtonEnabled(btnFullQuick, true, BTN_SLATE);
                setButtonEnabled(btnBoth, true, BTN_BOTH);
                setButtonEnabled(btnShare, report != null && report.isFile(), ACCENT_GREEN);
                setButtonEnabled(btnCopy, !summary.isEmpty(), BTN_SLATE);
                statusBanner.setTextColor(TEXT_ON_DARK);
                if (finalError != null || finalFailed < 0) {
                    statusBanner.setBackground(roundedBox(ACCENT_RED, 8));
                    statusBanner.setText("Probe failed: "
                        + (finalError != null ? Outcome.describe(finalError) : "engine returned -1"));
                } else {
                    int color = liveFailed > 0 || liveCrashed > 0 ? ACCENT_RED : ACCENT_GREEN;
                    statusBanner.setBackground(roundedBox(color, 8));
                    statusBanner.setText(String.format(Locale.ROOT,
                        "Done in %.1fs — %d passed, %d failed, %d skipped%s",
                        elapsedMs / 1000.0, livePassed, liveFailed, liveSkipped,
                        liveCrashed > 0 ? (", " + liveCrashed + " crashed") : ""));
                }
            });
        }, "amberlith-ui-run").start();
    }

    private void handleLiveLine(String line, boolean gpuOnly, boolean quietUi) {
        if (line == null || line.isEmpty()) return;
        String formatted = null;
        if (line.startsWith("{")) {
            try {
                JSONObject obj = new JSONObject(line);
                String type = obj.optString("type", "");
                if ("case".equals(type)) {
                    String suite = obj.optString("suite", "");
                    String name = obj.optString("name", "");
                    String res = obj.optString("result", "");
                    String detail = obj.optString("detail", "");
                    String reason = obj.optString("reason", "");
                    boolean isProbeSuite = "adreno".equals(suite) || "mali".equals(suite) || "soccost".equals(suite);
                    String tag = res.toUpperCase(Locale.ROOT);
                    String extra = "";
                    if ("skip".equals(res) && !detail.isEmpty()) {
                        extra = " (" + (reason.isEmpty() ? "" : reason + ": ") + detail + ")";
                    } else if ("fail".equals(res) && !detail.isEmpty()) {
                        extra = " (" + detail + ")";
                    } else if ("soccost".equals(suite) && !detail.isEmpty()) {
                        extra = " — " + detail;
                    }
                    String row = "[" + tag + "] " + suite + ": " + name + extra;
                    synchronized (uiLog) {
                        if ("pass".equals(res)) ++livePassed;
                        else if ("fail".equals(res)) ++liveFailed;
                        else if ("skip".equals(res)) ++liveSkipped;
                        else if ("crash".equals(res)) ++liveCrashed;
                        if (isProbeSuite || !"pass".equals(res)) {
                            summaryCases.add(row);
                        }
                    }
                    if (gpuOnly || isProbeSuite || !"pass".equals(res)) {
                        formatted = row;
                    }
                } else if ("metric".equals(type)) {
                    String mName = obj.optString("metric", "");
                    String unit = obj.optString("unit", "");
                    double med = obj.optDouble("median", 0.0);
                    double mbps = obj.optDouble("mbps", 0.0);
                    if (gpuOnly) {
                        formatted = mbps > 0.0 && !"mbps".equals(unit)
                            ? String.format(Locale.ROOT, "  [METRIC] %s = %.2f %s (%.1f MB/s)", mName, med, unit, mbps)
                            : String.format(Locale.ROOT, "  [METRIC] %s = %.2f %s", mName, med, unit);
                    }
                } else if ("note".equals(type)) {
                    String text = obj.optString("text", "");
                    boolean isProbeNote = text.startsWith("adreno.") || text.startsWith("mali.")
                        || text.startsWith("soccost.") || text.startsWith("soccost:")
                        || text.startsWith("hardware.profile:");
                    boolean isHeaderNote = text.startsWith("Amberlith ") || text.startsWith("device:");
                    if (isProbeNote && !text.startsWith("adreno.ahb.probe:") && !text.startsWith("mali.ahb.probe:")) {
                        synchronized (uiLog) {
                            summaryNotes.add(text);
                        }
                    }
                    if (gpuOnly || isProbeNote || isHeaderNote) {
                        formatted = "  " + text;
                    }
                } else if ("summary".equals(type)) {
                    synchronized (uiLog) {
                        livePassed = obj.optInt("passed", livePassed);
                        liveFailed = obj.optInt("failed", liveFailed);
                        liveSkipped = obj.optInt("skipped", liveSkipped);
                        liveCrashed = obj.optInt("crashed", liveCrashed);
                    }
                    formatted = String.format(Locale.ROOT,
                        "\n=== Summary: passed=%d failed=%d skipped=%d crashed=%d ===",
                        livePassed, liveFailed, liveSkipped, liveCrashed);
                }
            } catch (Throwable ignored) {
                if (gpuOnly) formatted = line;
            }
        } else if (line.startsWith("AMBERLITH DONE")) {
            formatted = line;
        }
        if (formatted == null) return;
        boolean schedule;
        synchronized (uiLog) {
            if (uiLog.length() > 64000) {
                uiLog.delete(0, uiLog.length() - 48000);
            }
            uiLog.append(formatted).append('\n');
            schedule = !pendingFlush;
            pendingFlush = true;
        }
        if (schedule && !quietUi) {
            runOnUiThread(this::flushUiLogNow);
        }
    }

    private void flushUiLogNow() {
        String text;
        int p, f, s;
        synchronized (uiLog) {
            pendingFlush = false;
            text = uiLog.toString();
            p = livePassed;
            f = liveFailed;
            s = liveSkipped;
        }
        logView.setText(text);
        if (running.get()) {
            statusBanner.setText(String.format(Locale.ROOT,
                "Running... (%d passed, %d failed, %d skipped)", p, f, s));
        }
        logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));
    }

    private String buildSummaryText(boolean gpuOnly, long elapsedMs, File report) {
        StringBuilder sb = new StringBuilder();
        sb.append("Amberlith ").append(gpuOnly ? "GPU Probe" : "Full Quick").append(" Summary\n");
        sb.append("Device: ").append(deviceDescription()).append('\n');
        if (!quickGpuLine.isEmpty()) {
            sb.append("GPU: ").append(quickGpuLine).append('\n');
        }
        synchronized (uiLog) {
            sb.append(String.format(Locale.ROOT, "Result: passed=%d failed=%d skipped=%d crashed=%d (%.1fs)\n",
                livePassed, liveFailed, liveSkipped, liveCrashed, elapsedMs / 1000.0));
            if (!summaryCases.isEmpty()) {
                sb.append("\nCases:\n");
                for (String c : summaryCases) sb.append("  ").append(c).append('\n');
            }
            if (!summaryNotes.isEmpty()) {
                sb.append("\nGPU Details:\n");
                for (String n : summaryNotes) sb.append("  ").append(n).append('\n');
            }
        }
        if (report != null) {
            sb.append("\nReport: ").append(report.getName()).append(" (").append(report.length()).append(" bytes)\n");
        }
        return sb.toString();
    }

    private void copySummaryToClipboard() {
        if (lastSummaryText.isEmpty()) return;
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("Amberlith GPU Summary", lastSummaryText));
            Toast.makeText(this, "Summary copied to clipboard", Toast.LENGTH_SHORT).show();
        }
    }

    private void shareAndSaveReport() {
        File report = lastReportFile != null && lastReportFile.isFile()
            ? lastReportFile
            : resolveLatestReport(amberlithFolder);
        if (report == null || !report.isFile()) {
            Toast.makeText(this, "No report.jsonl found yet", Toast.LENGTH_SHORT).show();
            return;
        }
        String safeModel = Build.MODEL.replaceAll("[^A-Za-z0-9._-]+", "_");
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        String displayName = "amberlith-" + safeModel + "-" + stamp + ".jsonl";

        String savedWhere = saveCopyToDownloads(report, displayName);
        if (savedWhere != null) {
            Toast.makeText(this, "Saved to " + savedWhere, Toast.LENGTH_LONG).show();
        }

        File runsDir = new File(amberlithFolder, "runs");
        Uri uri = ReportProvider.uriFor(runsDir, report, displayName);
        Intent share = new Intent(Intent.ACTION_SEND);
        if (uri != null) {
            share.setType("text/plain");
            share.putExtra(Intent.EXTRA_STREAM, uri);
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            share.setClipData(ClipData.newUri(getContentResolver(), displayName, uri));
        } else {
            share.setType("text/plain");
        }
        share.putExtra(Intent.EXTRA_SUBJECT, "Amberlith GPU Probe - " + Build.MANUFACTURER + " " + Build.MODEL);
        if (!lastSummaryText.isEmpty()) {
            share.putExtra(Intent.EXTRA_TEXT, lastSummaryText);
        }
        try {
            startActivity(Intent.createChooser(share, "Share Amberlith GPU Report"));
        } catch (Throwable t) {
            Log.w("amberlith", "share intent failed: " + Outcome.describe(t));
            copySummaryToClipboard();
        }
    }

    private String saveCopyToDownloads(File report, String displayName) {
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                ContentResolver cr = getContentResolver();
                ContentValues cv = new ContentValues();
                cv.put(MediaStore.Downloads.DISPLAY_NAME, displayName);
                cv.put(MediaStore.Downloads.MIME_TYPE, "text/plain");
                cv.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/Amberlith");
                Uri item = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, cv);
                if (item != null) {
                    try (FileInputStream in = new FileInputStream(report);
                         OutputStream out = cr.openOutputStream(item)) {
                        if (out != null) {
                            copyStream(in, out);
                            return "Downloads/Amberlith/" + displayName;
                        }
                    }
                }
            }
            File dl = getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
            if (dl != null && (dl.isDirectory() || dl.mkdirs())) {
                File dest = new File(dl, displayName);
                try (FileInputStream in = new FileInputStream(report);
                     FileOutputStream out = new FileOutputStream(dest)) {
                    copyStream(in, out);
                }
                return dest.getPath();
            }
        } catch (Throwable t) {
            Log.w("amberlith", "saving report copy failed: " + Outcome.describe(t));
        }
        return null;
    }

    private static void copyStream(FileInputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[8192];
        for (int n; (n = in.read(buf)) > 0;) out.write(buf, 0, n);
        out.flush();
    }

    private static File resolveLatestReport(File folder) {
        if (folder == null) return null;
        File lastRun = new File(folder, "last-run");
        if (!lastRun.isFile()) return null;
        try {
            String rel = readSmallText(lastRun, 512).trim();
            if (!rel.startsWith("runs/")) return null;
            File report = new File(new File(folder, rel), "report.jsonl");
            return report.isFile() ? report : null;
        } catch (IOException e) {
            return null;
        }
    }

    private static String readSmallText(File f, int maxBytes) throws IOException {
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            char[] buf = new char[Math.min(maxBytes, 1024)];
            int total = 0;
            for (int n; (n = r.read(buf)) > 0;) {
                sb.append(buf, 0, n);
                total += n;
                if (total >= maxBytes) break;
            }
        }
        return sb.toString();
    }

    private static Map<String, String> parseKv(String raw) {
        Map<String, String> out = new LinkedHashMap<>();
        if (raw == null) return out;
        for (String part : raw.split(";")) {
            int eq = part.indexOf('=');
            if (eq > 0) {
                out.put(part.substring(0, eq).trim(), part.substring(eq + 1).trim());
            }
        }
        return out;
    }
}
