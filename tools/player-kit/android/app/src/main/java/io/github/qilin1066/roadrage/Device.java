package io.github.qilin1066.roadrage;

import android.app.ActivityManager;
import android.content.Context;
import android.os.storage.StorageManager;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

// What a build needs of the system: the app's folders and programs, and the memory there is. A class of its own so
// the tests can run DeviceBuild on a PC (tools/tests/android).
abstract class Device {
    final File files;      // the app's own folder: the games' data folders, the build's log
    final Path recompile;  // what is made here: the unpacked compiler kit, the built games
    final Path shared;     // the imported discs

    Device(File files, Path recompile, Path shared) {
        this.files = files;
        this.recompile = recompile;
        this.shared = shared;
    }

    abstract String appId();  // another for each installed version: what an earlier one built is built again
    abstract List<String> clang();
    abstract List<String> qilin();
    abstract InputStream openKit() throws IOException;
    abstract long freeMemory();
    List<String> traced(List<String> program) { return program; }
    void warn(String what, Exception error) {}
    void linked(Game game, Path library) throws IOException {}  // (the self-test's, for a check on a PC)

    long freeSpace(Path folder) { return folder.toFile().getUsableSpace(); }
    // `bytes` of what freeSpace() counts made free now, where that takes removing something.
    void makeRoom(Path folder, long bytes) throws IOException {}
    File log() { return new File(files, "device-build.log"); }

    static Device of(Context context) {
        File external = context.getExternalFilesDir(null);
        return new Android(context.getApplicationContext(), external != null ? external : context.getFilesDir());
    }

    private static final class Android extends Device {
        private final Context context;

        Android(Context context, File shared) {
            super(context.getFilesDir(), context.getDir("recompile", Context.MODE_PRIVATE).toPath(), shared.toPath());
            this.context = context;
        }

        private File tool(String name) {
            return new File(context.getApplicationInfo().nativeLibraryDir, "lib" + name + ".so");
        }

        @Override String appId() {
            File apk = new File(context.getApplicationInfo().sourceDir);
            return apk.getPath() + ":" + apk.length() + ":" + apk.lastModified();
        }
        @Override List<String> clang() { return List.of(tool("qilin_clang").getPath()); }
        @Override List<String> qilin() { return List.of(tool("qilin_lift").getPath()); }
        @Override InputStream openKit() throws IOException { return context.getAssets().open("device-kit.zip"); }
        @Override long freeMemory() {
            ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
            context.getSystemService(ActivityManager.class).getMemoryInfo(memory);
            return memory.availMem;
        }
        // Other apps' caches count as free in Android's settings, but are removed only for an app that asks: a device
        // with room for the disc by its own count was refused, or was full halfway.
        @Override long freeSpace(Path folder) {
            long now = super.freeSpace(folder);
            try {
                StorageManager storage = context.getSystemService(StorageManager.class);
                return Math.max(now, storage.getAllocatableBytes(storage.getUuidForPath(folder.toFile())));
            } catch (IOException | RuntimeException e) {
                warn("Android doesn't say how much can be freed", e);
                return now;
            }
        }
        @Override void makeRoom(Path folder, long bytes) throws IOException {
            if (super.freeSpace(folder) >= bytes) return;
            StorageManager storage = context.getSystemService(StorageManager.class);
            storage.allocateBytes(storage.getUuidForPath(folder.toFile()), bytes);
        }
        // The self-test APK runs each program under its tracer (selftest-trace.c): a call the system
        // call filter refuses is named in the log.
        @Override List<String> traced(List<String> program) {
            File tracer = tool("qilin_trace");
            if (!BuildConfig.DEBUG || !tracer.exists()) return program;
            List<String> all = new ArrayList<>(List.of(tracer.getPath()));
            all.addAll(program);
            return all;
        }
        @Override void warn(String what, Exception error) { Log.w("QilinImport", what, error); }
    }
}
