package io.github.qilin1066.roadrage;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.List;

// Import the player's extracted Xbox disc and build the game on the device.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2, IMPORT_IMAGE = 3, BACK_UP = 4, RESTORE = 5;

    // The copy or build under way belongs to the process, not to one activity: Android makes a new activity for
    // some changes (the language, the display's size, a controller connected), which knew nothing of the work and
    // offered to start it again, and the old one crashed the app showing its message. Main thread only.
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static LauncherActivity current;
    private static Thread work;
    private static boolean stoppable, stopping;
    private static String progress = "", outcome;
    private static String[] unseen;  // a message (title, text) no activity was there to show

    private Button play, stop, choose, chooseImage, log, backUp, restore;
    private TextView status;

    static File gameFolder(Context context) {
        return DeviceBuild.importedImage(context, importDestination(context));
    }
    private static File importDestination(Context context) {
        File directory = context.getExternalFilesDir(null);
        return new File(directory != null ? directory : context.getFilesDir(), "disc");
    }
    // The runtime's data folder (GameActivity's XDG_DATA_HOME, with settings.cpp's default_data_folder).
    static File dataFolder(Context context) {
        return new File(context.getFilesDir(), "qilin/" + context.getString(R.string.qilin_game));
    }
    static File gameLog(Context context) {
        return new File(dataFolder(context), context.getString(R.string.qilin_game) + ".log");
    }
    static File previousGameLog(Context context) {
        return new File(dataFolder(context), context.getString(R.string.qilin_game) + "-previous.log");
    }

    private static boolean complete(File folder) {
        File xbe = executable(folder);
        return xbe != null && xbe.isFile();
    }
    // The folder's default.xbe in whatever capitals it has (an extraction may write DEFAULT.XBE, which the folder
    // check took and the import then refused, after copying the whole disc), or null.
    static File executable(File folder) {
        File plain = new File(folder, "default.xbe");
        if (plain.isFile()) return plain;
        File[] files = folder.listFiles();
        if (files != null)
            for (File f : files)
                if (f.isFile() && f.getName().equalsIgnoreCase("default.xbe")) return f;
        return null;
    }
    private boolean hasVulkan13() {
        for (FeatureInfo f : getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name) && f.version >= 0x00403000) return true;
        return false;
    }
    private Button button(LinearLayout view, String text, View.OnClickListener pressed) {
        Button button = new Button(this);
        button.setText(text);
        button.setAllCaps(false);
        button.setOnClickListener(pressed);
        view.addView(button);
        return button;
    }
    // A picker of the system's: a few devices (televisions) have none, which ended the app.
    private void pick(Intent intent, int request) {
        try {
            startActivityForResult(intent, request);
        } catch (ActivityNotFoundException e) {
            message("No file picker", "This device has no app to choose files with. Install a file manager that can, then try again.");
        }
    }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView name = new TextView(this);
        name.setText(getString(R.string.app_name)); name.setTextSize(28);
        name.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(name);
        TextView notice = new TextView(this);
        notice.setText("Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3");
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        TextView instruction = new TextView(this);
        instruction.setText("Choose the folder containing default.xbe and the files from your own USA Xbox disc. "
            + "Or choose its disc image (.iso), which is copied and extracted here: that needs free space for both. "
            + "If the image is split in parts, select all of them together. "
            + "The game builds on this Android device.");
        instruction.setPadding(0, 8, 0, 12); view.addView(instruction);
        choose = button(view, "Choose game folder", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        chooseImage = button(view, "Choose disc image", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), IMPORT_IMAGE));
        play = button(view, "Play", v -> {
            if (work != null) return;
            if (DeviceBuild.ready(this)) startActivity(new Intent(this, GameActivity.class));
            else buildGame();
        });
        stop = button(view, "Stop", v -> {
            if (work == null || !stoppable || stopping) return;
            stopping = true;
            progress = "Stopping…";
            work.interrupt();
            update();
        });
        button(view, "Setup help", v -> message(getString(R.string.app_name),
            "Import the extracted files or the disc image of your own USA Xbox disc. Keep the app open while it copies and builds. "
            + "Connect a game controller to play.\n\nYour saves stay in this app: use Back up saves before you uninstall it or change phones."));
        backUp = button(view, "Back up saves", v -> {
            if (!SaveBackup.exists(dataFolder(this))) { message("No saves yet", "The game hasn't saved anything on this device."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/zip").addCategory(Intent.CATEGORY_OPENABLE)
                .putExtra(Intent.EXTRA_TITLE, getString(R.string.qilin_game) + "-saves.zip"), BACK_UP);
        });
        restore = button(view, "Restore saves", v -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), RESTORE));
        log = button(view, "Save troubleshooting log", v -> {
            if (!DeviceBuild.log(this).isFile() && !gameLog(this).isFile()) { message("No log yet", "Build or start the game first."); return; }
            pick(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain").addCategory(Intent.CATEGORY_OPENABLE)
                .putExtra(Intent.EXTRA_TITLE, getString(R.string.qilin_game) + "-log.txt"), EXPORT_LOG);
        });
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        current = this;
        update();
        if (unseen != null) {
            String[] text = unseen;
            unseen = null;
            message(text[0], text[1]);
        }
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        if (BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false)) selfTest();
        else tidy();
    }
    @Override protected void onDestroy() {
        if (current == this) current = null;
        super.onDestroy();
    }

    interface Work {
        void run(Context app) throws Exception;
    }
    // One piece of work at a time, on its own thread; `failure` titles the message if it fails.
    private void start(String first, boolean canStop, String failure, Work task) {
        if (work != null) return;
        Context app = getApplicationContext();
        progress = first;
        outcome = null;
        stoppable = canStop;
        stopping = false;
        work = new Thread(() -> {
            Exception error = null;
            try {
                task.run(app);
            } catch (Exception e) {
                error = e;
            }
            Exception failed = error;
            MAIN.post(() -> finished(failure, failed));
        }, "launcher-work");
        update();
        work.start();
    }
    private static void finished(String failure, Exception failed) {
        boolean stopped = stopping;
        work = null;
        stopping = false;
        if (failed != null) android.util.Log.w("QilinLauncher", failure, failed);
        String[] text = failed == null || stopped ? null : new String[] { failure, reason(failed) };
        if (current == null || current.isFinishing()) {
            if (text != null) unseen = text;
            return;
        }
        current.update();
        if (text != null) current.message(text[0], text[1]);
    }
    private static void say(String value) {
        MAIN.post(() -> {
            if (work == null || stopping) return;
            progress = value;
            if (current != null) current.status.setText(value);
        });
    }

    // What an import or a build Android ended with the app left behind: a disc image's copy alone is gigabytes,
    // and stayed until the next image was imported.
    private void tidy() {
        if (work != null) return;
        File data = dataFolder(this);
        if (!DeviceBuild.hasLeftovers(this, importDestination(this)) && !SaveBackup.interrupted(data)) return;
        start("Removing an unfinished copy…", false, "Could not remove an unfinished copy", app -> {
            SaveBackup.recover(data);
            DeviceBuild.removeLeftovers(app, importDestination(app));
        });
    }
    private void selfTest() {
        start("Self-test…", false, "Self-test", app -> {
            String result;
            try {
                DeviceBuild.selfTest(app, LauncherActivity::say);
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            Files.write(DeviceBuild.log(app).toPath(), result.getBytes(StandardCharsets.UTF_8),
                StandardOpenOption.CREATE, StandardOpenOption.APPEND);
            String shown = result.trim();
            MAIN.post(() -> outcome = shown);
        });
    }
    private void update() {
        boolean busy = work != null;
        for (Button button : new Button[] { choose, chooseImage, log, backUp, restore }) button.setEnabled(!busy);
        stop.setVisibility(busy && stoppable ? View.VISIBLE : View.GONE);
        stop.setEnabled(!stopping);
        // The screen stays on meanwhile: once it is off, Android slows or stops the app and its compilers.
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (busy) { status.setText(progress); play.setEnabled(false); return; }
        boolean supported = hasVulkan13();
        boolean imported = complete(gameFolder(this));
        boolean ready = imported && DeviceBuild.ready(this);
        status.setText(outcome != null ? outcome : !supported ? "This device needs a Vulkan 1.3 driver to play."
            : ready ? "Ready to play" : imported ? "Ready to build on this device" : "Choose your disc folder to get started");
        choose.setText(imported ? "Change game folder" : "Choose game folder");
        play.setText(ready ? "Play" : "Build game");
        play.setEnabled(supported && imported);
    }
    private void buildGame() {
        start("Preparing…", true, "Could not build the game", app -> DeviceBuild.build(app, LauncherActivity::say));
    }

    private void message(String title, String text) {
        // (A copy or build that ends after the player has left the app: a dialog on the closed window ended the app.)
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }
    // What went wrong, for the player: a full device said as that.
    private static String reason(Exception e) {
        for (Throwable t = e; t != null; t = t.getCause()) {
            String text = String.valueOf(t.getMessage());
            if (text.contains("ENOSPC") || text.contains("No space left") || text.contains("EDQUOT") || text.contains("quota exceeded"))
                return "There isn't enough free space on this device. Free some, then try again.";
        }
        String text = e.getMessage();
        return text == null || text.isEmpty() ? e.toString() : text;
    }
    // The image copied beside the folder it is extracted to (the extractor needs a file it can open by name), then
    // removed. A split image's parts go into one folder under their own names, which is how the extractor finds them.
    private static void importDiscImage(Context app, List<Uri> parts, File folder) throws IOException, InterruptedException {
        ContentResolver resolver = app.getContentResolver();
        File images = new File(folder.getParentFile(), DeviceBuild.IMAGE_COPY);
        try {
            DeviceBuild.emptyFolder(images);
            long size = 0;
            for (Uri part : parts) size += DocumentTree.size(resolver, part);
            long free = images.getUsableSpace();
            if (free > 0 && size > free)  // (found out after copying gigabytes)
                throw new IOException("The disc image needs " + megabytes(size) + " here while it is extracted, and " + megabytes(free)
                    + " are free. Free some, or extract the disc on a PC and use \"Choose game folder\".");
            File first = null;
            long copied = 0;
            for (Uri part : parts) {
                File image = new File(images, DocumentTree.fileName(resolver, part));
                if (image.exists()) throw new IOException("Two of the chosen files are named " + image.getName() + ". Choose one disc image, or the parts of one.");
                long before = copied;
                DocumentTree.copyFile(resolver, part, image, 64L << 20,
                    total -> say("Copying the disc image… " + ((before + total) >> 20) + " MB copied"));
                copied += image.length();
                if (first == null || image.getName().compareToIgnoreCase(first.getName()) < 0) first = image;
            }
            say("Extracting the disc image…");
            DeviceBuild.extractDisc(app, first, folder);
        } finally {
            DeviceBuild.remove(images);
        }
    }
    private static String megabytes(long bytes) { return ((bytes + (1 << 20) - 1) >> 20) + " MB"; }

    private static void copyTree(Context app, Uri tree, File into) throws IOException {
        ContentResolver resolver = app.getContentResolver();
        String disc = DocumentTree.discFolder(resolver, tree, DocumentsContract.getTreeDocumentId(tree));
        // (A full device was found only after gigabytes were copied.)
        DocumentTree.checkRoom(into.getParentFile(), DocumentTree.treeSize(resolver, tree, disc, true));
        DocumentTree.copy(resolver, tree, disc, into, 0, true, 64L << 20,
            total -> say("Preparing your game… " + (total >> 20) + " MB copied"));
    }
    private static void exportLog(Context app, OutputStream out) throws IOException {
        for (File file : new File[] { DeviceBuild.log(app), gameLog(app), previousGameLog(app) }) {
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
    private boolean gameRunning() {
        List<ActivityManager.RunningAppProcessInfo> all = getSystemService(ActivityManager.class).getRunningAppProcesses();
        if (all == null) return false;
        for (ActivityManager.RunningAppProcessInfo process : all)
            if (process.processName.endsWith(":game")) return true;
        return false;
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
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
        case IMPORT_IMAGE:
            start("Copying the game…", true, "Could not complete the copy", app ->
                DeviceBuild.importImage(app, importDestination(app), temporary -> {
                    if (request == IMPORT_IMAGE) importDiscImage(app, chosen, temporary);
                    else copyTree(app, uri, temporary);
                    if (!complete(temporary))
                        throw new IOException("Choose the extracted Xbox disc folder containing default.xbe.");
                    say("Checking the disc…");
                    DeviceBuild.checkDisc(app, temporary);
                }));
            break;
        case EXPORT_LOG:
            start("Saving the log…", false, "Could not save the log", app -> {
                try (OutputStream out = openOutput(app, uri)) { exportLog(app, out); }
            });
            break;
        case BACK_UP:
            start("Backing up your saves…", false, "Could not back up the saves", app -> {
                try (OutputStream out = openOutput(app, uri)) { SaveBackup.write(dataFolder(app), out); }
            });
            break;
        case RESTORE:
            if (gameRunning()) { message("The game is running", "Leave the game first, then restore your saves."); return; }
            start("Restoring your saves…", false, "Could not restore the saves", app -> {
                try (java.io.InputStream in = app.getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new IOException("Cannot open the chosen file.");
                    SaveBackup.restore(dataFolder(app), in);
                }
            });
            break;
        default:
            break;
        }
    }
}
