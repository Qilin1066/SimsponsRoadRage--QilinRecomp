package io.github.qilin1066.roadrage;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

// Import the player's extracted Xbox disc and build the game on the device.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2, IMPORT_IMAGE = 3;
    private Button play, choose, chooseImage, log;
    private boolean copying, building;
    private TextView status;
    static File gameFolder(Context context) {
        return DeviceBuild.importedImage(context, importDestination(context));
    }
    private static File importDestination(Context context) {
        File directory = context.getExternalFilesDir(null);
        return new File(directory != null ? directory : context.getFilesDir(), "disc");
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
    private String title() { return getString(R.string.app_name); }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView name = new TextView(this);
        name.setText(title()); name.setTextSize(28);
        name.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(name);
        TextView notice = new TextView(this);
        notice.setText("Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3");
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        TextView instruction = new TextView(this);
        instruction.setText("Choose the folder containing default.xbe and the files from your own USA Xbox disc. "
            + "Or choose its disc image (.iso), which is copied and extracted here: that needs free space for both. "
            + "The game builds on this Android device.");
        instruction.setPadding(0, 8, 0, 12); view.addView(instruction);
        choose = new Button(this); choose.setAllCaps(false); view.addView(choose);
        choose.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        chooseImage = new Button(this); chooseImage.setText("Choose disc image"); chooseImage.setAllCaps(false); view.addView(chooseImage);
        chooseImage.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), IMPORT_IMAGE));
        play = new Button(this); play.setText("Play"); play.setAllCaps(false); view.addView(play);
        play.setOnClickListener(v -> {
            if (DeviceBuild.ready(this)) startActivity(new Intent(this, GameActivity.class));
            else buildGame();
        });
        Button help = new Button(this);
        help.setText("Setup help");
        view.addView(help);
        help.setOnClickListener(v -> message(getString(R.string.app_name),
            "Import the extracted files or the disc image of your own USA Xbox disc. Keep the app open while it copies and builds. Connect a game controller to play."));
        log = new Button(this); log.setText("Save troubleshooting log"); log.setAllCaps(false); view.addView(log);
        log.setOnClickListener(v -> {
            if (logFiles().isEmpty()) { message("No log yet", "Start the game first."); return; }
            startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, getString(R.string.qilin_game) + "-troubleshooting.log"), EXPORT_LOG);
        });
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        update();
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        if (BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false)) selfTest();
    }
    private void selfTest() {
        building = true; update();
        new Thread(() -> {
            String result;
            try {
                DeviceBuild.selfTest(this, value -> runOnUiThread(() -> status.setText(value)));
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            try {
                java.nio.file.Files.write(DeviceBuild.log(this).toPath(), result.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    java.nio.file.StandardOpenOption.CREATE, java.nio.file.StandardOpenOption.APPEND);
            } catch (IOException ignored) {}
            String shown = result.trim();
            runOnUiThread(() -> { building = false; update(); status.setText(shown); });
        }, "self-test").start();
    }
    private File gameLog() {
        String game = getString(R.string.qilin_game);
        return new File(getFilesDir(), "qilin/" + game + "/" + game + ".log");
    }
    private java.util.List<File> logFiles() {
        java.util.List<File> parts = new java.util.ArrayList<>();
        for (File f : new File[] { DeviceBuild.log(this), gameLog() })
            if (f.isFile()) parts.add(f);
        return parts;
    }
    private void update() {
        choose.setEnabled(!copying && !building);
        chooseImage.setEnabled(!copying && !building);
        // The screen stays on meanwhile: once it is off, Android slows or stops the app and its compilers.
        if (copying || building) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        log.setEnabled(!copying && !building);
        if (copying || building) { play.setEnabled(false); return; }
        boolean supported = hasVulkan13();
        boolean imported = complete(gameFolder(this));
        boolean ready = imported && DeviceBuild.ready(this);
        status.setText(!supported ? "This device needs a Vulkan 1.3 driver to play."
            : ready ? "Ready to play" : imported ? "Ready to build on this device" : "Choose your disc folder to get started");
        choose.setText(imported ? "Change game folder" : "Choose game folder");
        play.setText(ready ? "Play" : "Build game");
        play.setEnabled(supported && imported);
    }
    private void buildGame() {
        if (building || copying) return;
        building = true;
        update();
        new Thread(() -> {
            try {
                DeviceBuild.build(this, value -> runOnUiThread(() -> status.setText(value)));
                runOnUiThread(() -> { building = false; update(); });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    building = false;
                    update();
                    message("Could not build the game", reason(e));
                });
            }
        }, "game-build").start();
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
    // The image copied beside the folder it is extracted to (the extractor needs a file it can open by name), then removed.
    private void importDiscImage(Uri uri, File folder) throws IOException, InterruptedException {
        File image = new File(folder.getParentFile(), "disc.importing.iso");
        java.nio.file.Files.deleteIfExists(image.toPath());  // one a stopped import left
        // Room for the image and its files both (the copy stays until they are out).
        long size = DocumentTree.size(getContentResolver(), uri);
        if (size > 0) DocumentTree.checkRoom(folder.getParentFile(), 2 * size);
        try {
            DocumentTree.copyFile(getContentResolver(), uri, image, 64L << 20,
                total -> runOnUiThread(() -> status.setText("Copying the disc image… " + (total >> 20) + " MB copied")));
            runOnUiThread(() -> status.setText("Extracting the disc image…"));
            DeviceBuild.extractDisc(this, image, folder);
        } finally {
            java.nio.file.Files.deleteIfExists(image.toPath());
        }
    }
    private long copyTree(Uri tree, String id, File into, long copied) throws IOException {
        DocumentTree.checkRoom(into.getParentFile(), DocumentTree.treeSize(getContentResolver(), tree, id, true));
        return DocumentTree.copy(getContentResolver(), tree, id, into, copied, true, 64L << 20,
            total -> runOnUiThread(() -> status.setText("Preparing your game… " + (total >> 20) + " MB copied")));
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (copying) return;
        Uri uri = data.getData();
        copying = true; update();
        status.setText(request == EXPORT_LOG ? "Exporting log…" : "Copying the game…");
        new Thread(() -> {
            try {
                if (request == IMPORT || request == IMPORT_IMAGE) {
                    DeviceBuild.importImage(this, importDestination(this), "disc.importing", temporary -> {
                        if (request == IMPORT_IMAGE) importDiscImage(uri, temporary);
                        else copyTree(uri, DocumentTree.discFolder(getContentResolver(), uri, DocumentsContract.getTreeDocumentId(uri)), temporary, 0);
                        if (!complete(temporary))
                            throw new IOException("Choose the extracted Xbox disc folder containing default.xbe.");
                        DeviceBuild.checkDisc(this, temporary);
                    });
                } else if (request == EXPORT_LOG) {
                    // "wt": over a file chosen again, a shorter log left the end of the longer one after it.
                    try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                        if (out == null) throw new IOException("Cannot write the log.");
                        byte[] buffer = new byte[65536]; int n;
                        // The build's log and the game's own, both: with a build log there, the game's was never saved.
                        for (File part : logFiles()) {
                            out.write(("== " + part.getName() + " ==\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
                            try (InputStream in = new FileInputStream(part)) {
                                while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
                            }
                        }
                    }
                }
                runOnUiThread(() -> { copying = false; update(); });
            } catch (Exception e) {
                String what = request == EXPORT_LOG ? "Could not save the log" : "Could not complete the copy";
                runOnUiThread(() -> { copying = false; update(); message(what, reason(e)); });
            }
        }, "disc-copy").start();
    }
}
