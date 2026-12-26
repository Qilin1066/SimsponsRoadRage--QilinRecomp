package io.github.qilin1066.roadrage;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.ApplicationExitInfo;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.UriPermission;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

// The games made here, each from the player's own Xbox disc: add one, build it on the device, choose which to play.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2, IMPORT_IMAGE = 3, BACK_UP = 4, RESTORE = 5, NOTIFY = 6;

    // The copy or build under way belongs to the process, not to one activity: Android makes a new activity for
    // some changes (the language, the display's size, a controller connected), which knew nothing of the work and
    // offered to start it again, and the old one crashed the app showing its message. Main thread only.
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static LauncherActivity current;
    private static Thread work;
    private static boolean stoppable, stopping;
    private static CancellationSignal stopSignal;  // Stop, for the app a chosen file is in
    private static boolean shown;                  // the player is looking at this screen
    private static String progress = "", outcome;
    private static String[] unseen;  // a message (title, text) no activity was there to show
    private static Runnable next;    // what to ask once the work is done, by whichever activity is there

    private Device device;
    private Button play, stop, choose, chooseImage, log, backUp, restore, remove;
    private LinearLayout list;
    private List<Game> listed;  // the games in `list`
    private ScrollView scroll;
    private TextView status;
    private boolean starting;  // Play is waiting for the last game to end
    // A game or a picker has been asked for and hasn't covered this screen yet: a second tap opened another picker, or
    // took the game just started for the last one, still ending, and ended it five seconds later.
    private boolean leaving;
    private boolean resumed;

    // The game the buttons are for, by its key; the last one added or chosen.
    private static android.content.SharedPreferences settings(Context context) {
        return context.getSharedPreferences("launcher", MODE_PRIVATE);
    }
    private static void choose(Context context, Game game) {
        settings(context).edit().putString("game", game.key).apply();
    }
    // null: no game is here yet.
    private Game chosen(List<Game> games) {
        Game last = Game.find(settings(this).getString("game", ""));
        return games.contains(last) ? last : games.isEmpty() ? null : games.get(0);
    }
    private Game chosen() { return chosen(DeviceBuild.games(device)); }

    // The Vulkan version the device declares, 0 for none.
    private int vulkanVersion() {
        int version = 0;
        for (FeatureInfo f : getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name)) version = Math.max(version, f.version);
        return version;
    }
    private Button button(LinearLayout view, String text, View.OnClickListener pressed) {
        Button button = new Button(this);
        button.setText(Say.it(this, text));
        button.setAllCaps(false);
        button.setOnClickListener(pressed);
        view.addView(button);
        return button;
    }
    // A picker of the system's: a few devices (televisions) have none, which ended the app.
    private void pick(Intent intent, int request) {
        if (leaving) return;
        leaving = true;
        try {
            startActivityForResult(intent, request);
        } catch (ActivityNotFoundException e) {
            leaving = false;
            message("No file picker", "This device has no app to choose files with. Install a file manager that can, then try again.");
        }
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        device = Device.of(this);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView name = new TextView(this);
        name.setText(getString(R.string.app_name)); name.setTextSize(28);
        name.setTypeface(null, android.graphics.Typeface.BOLD);
        name.setAccessibilityHeading(true); view.addView(name);
        TextView notice = new TextView(this);
        notice.setText(Say.it(this, "Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3"));
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL); view.addView(list);
        play = button(view, "Play", v -> {
            Game game = chosen();
            if (work != null || game == null || leaving || starting) return;
            if (DeviceBuild.ready(device, game)) play(game, 25);
            else buildGame(game);
        });
        stop = button(view, "Stop", v -> {
            if (work == null || !stoppable || stopping) return;
            stopping = true;
            progress = "Stopping…";
            work.interrupt();
            stopSignal.cancel();
            update();
        });
        TextView instruction = new TextView(this);
        instruction.setText(Say.it(this, "Add a game from your own Xbox disc: its disc image (.iso), or the folder it was extracted to, the one "
            + "holding default.xbe. The app sees which game it is. If an image is split in parts, select all of them "
            + "together: hold one down until it is ticked, then tap the others."));
        instruction.setPadding(0, pad, 0, 12); view.addView(instruction);
        chooseImage = button(view, "Add a game from a disc image", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), IMPORT_IMAGE));
        choose = button(view, "Add a game from a folder", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        button(view, "Setup help", v -> message(getString(R.string.app_name), help()));
        backUp = button(view, "Back up saves", v -> {
            if (SaveBackup.saved(getFilesDir()).isEmpty()) { message("No saves yet", "No game has saved anything on this device."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/zip").addCategory(Intent.CATEGORY_OPENABLE)
                .putExtra(Intent.EXTRA_TITLE, "qilin-saves.zip"), BACK_UP);
        });
        restore = button(view, "Restore saves", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), RESTORE));
        log = button(view, "Save troubleshooting log", v -> {
            if (!hasLog()) { message("No log yet", "Build or start a game first."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain").addCategory(Intent.CATEGORY_OPENABLE)
                .putExtra(Intent.EXTRA_TITLE, "qilin-log.txt"), EXPORT_LOG);
        });
        remove = button(view, "Remove this game", v -> {
            Game game = chosen();
            if (work != null || game == null) return;
            if (gameRunning()) { message("A game is running", "Leave the game first, then remove it."); return; }
            new AlertDialog.Builder(this).setTitle(Say.it(this, "Remove " + game + "?"))
                .setMessage(Say.it(this, "This frees the space of its disc files and its build. Its saves stay. To play it again, add its disc again."))
                .setNegativeButton(Say.it(this, "Cancel"), null)
                .setPositiveButton(Say.it(this, "Remove"), (dialog, which) -> start("Removing " + game + "…", false, "Could not remove the game",
                    game + " is removed. Its saves are still here.", app -> DeviceBuild.removeGame(Device.of(app), game))).show();
        });
        scroll = new ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        // From Android 15 the screen reaches under the system's bars: the title was under the clock, and the last button
        // under the navigation buttons. (Before, there is nothing left to keep clear of here.)
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return WindowInsets.CONSUMED;
        });
        if (Build.VERSION.SDK_INT >= 35) {  // the bars' own icons, white on this light screen
            int dark = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            getWindow().getInsetsController().setSystemBarsAppearance(dark, dark);
        }
        current = this;
        update();
        if (unseen != null) {
            String[] text = unseen;
            unseen = null;
            message(text[0], text[1]);
        }
        goOn();
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        if (BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false)) selfTest();
        else tidy();
    }
    @Override protected void onStart() {
        super.onStart();
        shown = true;
        WorkService.seen(this);
    }
    @Override protected void onStop() {
        if (current == this) shown = false;
        super.onStop();
    }
    @Override protected void onResume() {
        super.onResume();
        leaving = false;
        resumed = true;
        device = Device.of(this);  // (the shared storage may have come back since)
        update();
        MAIN.postDelayed(this::tellGameExit, 1000);  // (Android notes a process's end a moment after it)
    }
    @Override protected void onPause() {
        resumed = false;
        super.onPause();
    }
    // A game that has just stopped by itself, said once.
    private void tellGameExit() {
        if (!resumed) return;
        List<ApplicationExitInfo> runs = GameExit.last(this);
        if (runs.isEmpty()) return;
        ApplicationExitInfo run = runs.get(0);
        if (run.getTimestamp() <= settings(this).getLong("exit", 0)) return;
        settings(this).edit().putLong("exit", run.getTimestamp()).apply();
        String text = GameExit.text(run.getReason(), run.getStatus(), run.getImportance());
        if (!text.isEmpty() && System.currentTimeMillis() - run.getTimestamp() < 10 * 60 * 1000) message("The game stopped", text);
    }
    @Override protected void onDestroy() {
        if (current == this) current = null;
        super.onDestroy();
    }

    private static String help() {
        StringBuilder text = new StringBuilder("The games this app can build, each from its own disc:\n");
        for (Game game : Game.ALL) text.append("\n• ").append(game);
        return text.append("\n\nThe Simpsons: Road Rage is the furthest along; the others are experimental. Other releases of these games "
            + "can't be built yet.\n\nEach game keeps its own disc files here, so it needs that much free space. You can go to another app "
            + "while one is copied or built, but it is quickest with this one open. A build that was stopped goes on where it was. After an update of the app, each game is built again, quickly where its "
            + "code hasn't changed.\n\n"
            + "To play, touch the screen for the controls drawn on it, or connect a game controller: they go while one is connected. "
            + "The cog at the top (or Back and Start together on a controller) opens the settings: the controls' size, how solid they are, "
            + "and a left-handed layout are on its Controls page.\n\nYour saves stay in this app: use Back up saves before you uninstall it or change phones. "
            + "It takes every game's.").toString();
    }

    // A game in a process of its own, which ends with it. One just left may still be ending: a second game's code
    // can't be loaded beside the first's, so this waits for it, and after five seconds ends what is left of it.
    private void play(Game game, int tries) {
        ActivityManager.RunningAppProcessInfo old = gameProcess();
        starting = old != null && tries > 0;
        if (starting) {
            show("Closing the last game…");
            play.setEnabled(false);
            MAIN.postDelayed(() -> { if (current == this && resumed && work == null) play(game, tries - 1); else starting = false; }, 200);
            return;
        }
        if (old != null) android.os.Process.killProcess(old.pid);
        update();
        leaving = true;
        startActivity(new Intent(this, GameActivity.class).putExtra(GameActivity.GAME, game.key));
    }

    interface Work {
        void run(Context app) throws Exception;
    }
    // One piece of work at a time, on its own thread; `failure` titles the message if it fails, `done` is said if it
    // doesn't (null: nothing but what the screen then shows).
    private void start(String first, boolean canStop, String failure, String done, Work task) {
        if (work != null) return;
        Context app = getApplicationContext();
        progress = first;
        outcome = null;
        stoppable = canStop;
        stopping = false;
        stopSignal = new CancellationSignal();
        work = new Thread(() -> {
            Exception error = null;
            try {
                task.run(app);
            } catch (Exception e) {
                error = e;
            } catch (OutOfMemoryError e) {
                error = new IOException("The app ran out of memory. Close your other apps, then try again.", e);
            }
            Exception failed = error;
            MAIN.post(() -> finished(app, failure, done, failed));
        }, "launcher-work");
        update();
        scroll.smoothScrollTo(0, 0);  // to its progress and Stop: the button pressed may be a screen below them
        // A copy or a build goes on while the player is in another app (WorkService), and says so.
        if (canStop) {
            if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
                requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS }, NOTIFY);
            WorkService.begin(app, first);
        }
        work.start();
    }
    private static void finished(Context app, String failure, String done, Exception failed) {
        boolean stopped = stopping;
        work = null;
        stopping = false;
        WorkService.end();
        if (failed != null) android.util.Log.w("QilinLauncher", failure, failed);
        String[] text = failed == null || stopped ? null : new String[] { failure, reason(failed) };
        if (failed == null && !stopped && done != null) outcome = done;
        if (stoppable && !shown && !stopped)
            WorkService.done(app, text != null ? text[0] : app.getString(R.string.app_name), text != null ? text[1] : done);
        if (current == null || current.isFinishing()) {
            if (text != null) unseen = text;
            return;
        }
        current.update();
        if (text != null) current.message(text[0], text[1]);
        current.goOn();
    }
    private void goOn() {
        Runnable question = work == null ? next : null;
        if (question == null) return;
        next = null;
        question.run();
    }
    private static void say(String value) {
        MAIN.post(() -> {
            if (work == null || stopping) return;
            progress = value;
            WorkService.say(value);
            if (current != null) current.show(value);
        });
    }

    // What is going on, read out by TalkBack when it changes: each new count of a copy's megabytes or a build's files
    // would never let it finish.
    private void show(String english) {
        String text = Say.it(this, english);
        String before = status.getText().toString();
        boolean count = !before.isEmpty() && text.replaceAll("\\d+", "").equals(before.replaceAll("\\d+", ""));
        status.setAccessibilityLiveRegion(count ? View.ACCESSIBILITY_LIVE_REGION_NONE : View.ACCESSIBILITY_LIVE_REGION_POLITE);
        if (!text.equals(before)) status.setText(text);
    }

    // The files of a chosen folder stay readable while they're copied: Android takes back what a picker gave once this
    // screen is closed (swiped away, say), and the copy going on without it then failed.
    private static void keep(Context app, List<Uri> chosen) {
        for (Uri uri : chosen) {
            try {
                app.getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException e) {
                android.util.Log.i("QilinLauncher", "Not kept: " + e.getMessage());  // its app doesn't offer it
            }
        }
    }
    private static void letGo(Context app) {
        for (UriPermission kept : app.getContentResolver().getPersistedUriPermissions())
            app.getContentResolver().releasePersistableUriPermission(kept.getUri(), Intent.FLAG_GRANT_READ_URI_PERMISSION);
    }

    // What an import or a build Android ended with the app left behind: a disc image's copy alone is gigabytes,
    // and stayed until the next image was imported.
    private void tidy() {
        if (work != null) return;
        letGo(this);
        List<File> saves = new ArrayList<>();
        for (String name : SaveBackup.folders()) {
            File data = SaveBackup.data(getFilesDir(), name);
            if (SaveBackup.interrupted(data)) saves.add(data);
        }
        if (!DeviceBuild.hasLeftovers(device) && saves.isEmpty()) return;
        start("Removing an unfinished copy…", false, "Could not remove an unfinished copy", !saves.isEmpty()
            ? "Your saves weren't restored: the app was closed first. The ones from before are still here."
            : "The last copy or build was cut off when the app was closed. A build goes on where it was; a copy has to be made again.", app -> {
            for (File data : saves) SaveBackup.recover(data);
            DeviceBuild.removeLeftovers(Device.of(app));
        });
    }
    private void selfTest() {
        start("Self-test…", false, "Self-test", null, app -> {
            String result;
            try {
                DeviceBuild.selfTest(Device.of(app), LauncherActivity::say);
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            Files.write(Device.of(app).log().toPath(), result.getBytes(StandardCharsets.UTF_8),
                StandardOpenOption.CREATE, StandardOpenOption.APPEND);
            String shown = result.trim();
            MAIN.post(() -> outcome = shown);
        });
    }
    // The game was built here and its disc's copy is on the shared storage, which Android doesn't give now. The app
    // asked for the disc again, as if it had never been there.
    private boolean storageAway() {
        return getExternalFilesDir(null) == null && Game.ALL.stream().anyMatch(game -> DeviceBuild.library(device, game).isFile());
    }
    static final String STORAGE_AWAY = "The device's storage isn't available right now, and the game is on it. If this stays so, restart the device.";
    private void update() {
        boolean busy = work != null;
        List<Game> games = DeviceBuild.games(device);
        Game game = chosen(games);
        // (The choices are made again only for other games: TalkBack and a controller lost their place at each tap.)
        if (!games.equals(listed)) {
            boolean focused = list.hasFocus();
            list.removeAllViews();
            for (Game each : games) {
                RadioButton choice = new RadioButton(this);
                choice.setText(Say.it(this, each.title));
                choice.setTextSize(16);
                choice.setOnClickListener(v -> { choose(this, each); outcome = null; update(); });
                list.addView(choice);
                if (focused && each == game) choice.requestFocus();
            }
            listed = games;
        }
        for (int i = 0; i < games.size(); ++i) {
            RadioButton choice = (RadioButton) list.getChildAt(i);
            choice.setChecked(games.get(i) == game);
            choice.setEnabled(!busy);
        }
        for (Button button : new Button[] { choose, chooseImage, log, backUp, restore }) button.setEnabled(!busy);
        remove.setVisibility(game != null ? View.VISIBLE : View.GONE);
        remove.setEnabled(!busy);
        stop.setVisibility(busy && stoppable ? View.VISIBLE : View.GONE);
        stop.setEnabled(!stopping);
        // The screen stays on meanwhile: once it is off, Android slows or stops the app and its compilers.
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (busy) { show(progress); play.setEnabled(false); return; }
        int vulkan = vulkanVersion();
        boolean supported = VulkanSupport.enough(vulkan);
        boolean ready = game != null && DeviceBuild.ready(device, game);
        String unsupported = VulkanSupport.status(vulkan);
        boolean away = game == null && storageAway();
        if (away) { choose.setEnabled(false); chooseImage.setEnabled(false); }
        if (!starting) show(outcome != null ? supported ? outcome : outcome + "\n" + unsupported : !supported ? unsupported
            : away ? STORAGE_AWAY : game == null ? "Add a game to get started" : ready ? "Ready to play" : "Ready to build on this device");
        play.setText(Say.it(this, ready ? "Play" : "Build game"));
        play.setEnabled(supported && game != null && !starting);
    }
    private void buildGame(Game game) {
        start("Preparing…", true, "Could not build " + game, game + " is ready to play.", app -> DeviceBuild.build(Device.of(app), game, LauncherActivity::say));
    }
    private void importGame(List<Uri> chosen, Work add) {
        keep(this, chosen);
        start("Copying the game…", true, "Could not add the game", "The game is copied. Next, tap Build game.", app -> {
            try {
                add.run(app);
            } finally {
                letGo(app);
            }
        });
    }

    private void message(String title, String text) {
        // (A copy or build that ends after the player has left the app: a dialog on the closed window ended the app.)
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this).setTitle(Say.it(this, title)).setMessage(Say.it(this, text)).setPositiveButton("OK", null).show();
    }
    // What went wrong, for the player: a full device said as that.
    private static String reason(Exception e) {
        for (Throwable t = e; t != null; t = t.getCause()) {
            String text = String.valueOf(t.getMessage());
            if (text.contains("ENOSPC") || text.contains("No space left") || text.contains("EDQUOT") || text.contains("quota exceeded"))
                return "There isn't enough free space on this device. Free some, then try again.";
        }
        if (LostSource.is(e)) return LostSource.TEXT;
        String text = e.getMessage();
        return text == null || text.isEmpty() ? e.toString() : text;
    }
    private List<File> gameLogs() {
        List<File> logs = new ArrayList<>();
        for (Game game : Game.ALL) logs.addAll(List.of(game.log(getFilesDir()), game.previousLog(getFilesDir())));
        logs.removeIf(file -> !file.isFile());
        return logs;
    }
    private boolean hasLog() { return device.log().isFile() || !gameLogs().isEmpty(); }
    // What a report is asked for first: the app's version, the device, and how the last games ended.
    private static String about(Context app) {
        StringBuilder text = new StringBuilder("==== this device\n");
        try {
            text.append("App ").append(app.getPackageManager().getPackageInfo(app.getPackageName(), 0).versionName).append('\n');
        } catch (PackageManager.NameNotFoundException e) {
            text.append("App version unknown\n");
        }
        Device device = Device.of(app);
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        app.getSystemService(ActivityManager.class).getMemoryInfo(memory);
        text.append(Build.MANUFACTURER).append(' ').append(Build.MODEL).append(", ").append(Build.SOC_MODEL).append(", Android ")
            .append(Build.VERSION.RELEASE).append(" (").append(Build.VERSION.SDK_INT).append(")\n")
            .append(memory.totalMem >> 20).append(" MB of memory, ").append(memory.availMem >> 20).append(" free; ")
            .append(device.freeSpace(app.getFilesDir().toPath()) >> 20).append(" MB of storage free\n");
        for (Game game : DeviceBuild.games(device))
            text.append(game).append(DeviceBuild.ready(device, game) ? ": built\n" : ": not built\n");
        for (ApplicationExitInfo run : GameExit.last(app))
            text.append("A game ended ").append(new java.util.Date(run.getTimestamp())).append(": reason ").append(run.getReason())
                .append(", status ").append(run.getStatus()).append(", ").append(run.getDescription()).append('\n');
        return text.append('\n').toString();
    }
    private static void exportLogs(List<File> logs, OutputStream out) throws IOException {
        for (File file : logs) {
            if (!file.isFile()) continue;
            out.write(("==== " + file.getName() + "\n").getBytes(StandardCharsets.UTF_8));
            Files.copy(file.toPath(), out);
            out.write('\n');
        }
    }
    // The chosen file, emptied first ("wt"): one replaced by something shorter kept its old end.
    private static OutputStream openOutput(Context app, Uri uri) throws IOException {
        OutputStream out = app.getContentResolver().openOutputStream(uri, "wt");
        if (out == null) throw new IOException("Cannot write the chosen file.");
        return out;
    }
    private ActivityManager.RunningAppProcessInfo gameProcess() {
        List<ActivityManager.RunningAppProcessInfo> all = getSystemService(ActivityManager.class).getRunningAppProcesses();
        if (all == null) return null;
        for (ActivityManager.RunningAppProcessInfo process : all)
            if (process.processName.endsWith(":game")) return process;
        return null;
    }
    private boolean gameRunning() { return gameProcess() != null; }

    private static InputStream openInput(Context app, Uri uri) throws IOException {
        InputStream in = app.getContentResolver().openInputStream(uri);
        if (in == null) throw new IOException("Cannot open the chosen file.");
        return in;
    }
    // A backup may hold several games' saves: which of them to put back is asked once it is known.
    private void lookAtBackup(Uri uri) {
        start("Looking at the backup…", false, "Could not restore the saves", null, app -> {
            Set<String> found;
            try (InputStream in = openInput(app, uri)) { found = SaveBackup.contents(in); }
            next = () -> current.askRestore(uri, found);
        });
    }
    private void askRestore(Uri uri, Set<String> found) {
        Game game = chosen();
        // (Saves the zip doesn't say the game of are the chosen game's.)
        Map<String, String> places = new LinkedHashMap<>();
        for (String owner : found) places.put(owner, !owner.isEmpty() ? owner : game != null ? game.saves : Game.ROAD_RAGE.saves);
        List<String> folders = new ArrayList<>(new LinkedHashSet<>(places.values()));
        CharSequence[] names = new CharSequence[folders.size()];
        boolean[] wanted = new boolean[folders.size()];
        for (int i = 0; i < names.length; ++i) {
            names[i] = SaveBackup.title(folders.get(i));
            wanted[i] = true;
        }
        new AlertDialog.Builder(this).setTitle(Say.it(this, "Replace the saves of:"))
            .setMultiChoiceItems(names, wanted, (dialog, which, on) -> wanted[which] = on)
            .setNegativeButton(Say.it(this, "Cancel"), null)
            .setPositiveButton(Say.it(this, "Restore"), (dialog, which) -> {
                places.values().removeIf(folder -> !wanted[folders.indexOf(folder)]);
                if (places.isEmpty()) return;
                if (gameRunning()) { message("A game is running", "Leave the game first, then restore your saves."); return; }
                start("Restoring your saves…", false, "Could not restore the saves", "Your saves are restored.", app -> {
                    try (InputStream in = openInput(app, uri)) { SaveBackup.restore(app.getFilesDir(), in, places); }
                });
            }).show();
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        leaving = false;
        if (result != RESULT_OK || data == null) return;
        List<Uri> chosen = new ArrayList<>();
        ClipData several = data.getClipData();
        if (several != null)
            for (int i = 0; i < several.getItemCount(); ++i)
                if (several.getItemAt(i).getUri() != null) chosen.add(several.getItemAt(i).getUri());
        if (chosen.isEmpty() && data.getData() != null) chosen.add(data.getData());
        if (chosen.isEmpty()) return;
        Uri uri = chosen.get(0);
        if (work != null) { message("Still busy", "Wait until the current work is done, then choose again."); return; }
        switch (request) {
        case IMPORT:
            importGame(chosen, app -> choose(app, Importer.folder(Device.of(app), app.getContentResolver(), uri, stopSignal, LauncherActivity::say)));
            break;
        case IMPORT_IMAGE:
            importGame(chosen, app -> choose(app, Importer.image(Device.of(app), app.getContentResolver(), chosen, stopSignal, LauncherActivity::say)));
            break;
        case EXPORT_LOG:
            List<File> logs = gameLogs();
            logs.add(0, device.log());
            start("Saving the log…", false, "Could not save the log", "The log is saved.", app -> {
                String about = about(app);
                try (OutputStream out = openOutput(app, uri)) { out.write(about.getBytes(StandardCharsets.UTF_8)); exportLogs(logs, out); }
            });
            break;
        case BACK_UP:
            start("Backing up your saves…", false, "Could not back up the saves",
                "Your saves are backed up. Keep a copy of the file somewhere other than this device.", app -> {
                // Made here first: a save that can't be read, or no room, ended the backup after the file chosen, often
                // the last backup, had been emptied for it.
                File made = new File(app.getCacheDir(), "saves.zip");
                try {
                    try (OutputStream out = Files.newOutputStream(made.toPath())) { SaveBackup.write(app.getFilesDir(), out); }
                    try (OutputStream out = openOutput(app, uri)) { Files.copy(made.toPath(), out); }
                } finally {
                    Files.deleteIfExists(made.toPath());
                }
            });
            break;
        case RESTORE:
            if (gameRunning()) { message("A game is running", "Leave the game first, then restore your saves."); return; }
            lookAtBackup(uri);
            break;
        default:
            break;
        }
    }
}
