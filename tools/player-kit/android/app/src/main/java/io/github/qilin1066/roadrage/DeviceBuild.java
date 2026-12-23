package io.github.qilin1066.roadrage;

import android.app.ActivityManager;
import android.content.Context;
import android.util.Log;
import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.FileVisitResult;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorCompletionService;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import java.util.stream.Collectors;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONException;
import org.json.JSONObject;

final class DeviceBuild {
    // Beside the imported game while it is made: the copy of the player's disc image, and the new game folder.
    static final String IMAGE_COPY = "disc.importing.image";
    private static final String STAGED_GAME = "disc.importing";

    // A program Android ended (SIGKILL), which it does when memory runs short.
    private static final class KilledException extends IOException {
        private static final long serialVersionUID = 1;
        KilledException() {
            super("Android stopped the compiler, which it does when memory runs short. Close your other apps, then tap Build game again.");
        }
    }

    // The CPU the app's libraries were installed for: ARM64 on a phone, x86_64 in CI's emulator
    // (the self-test APK). Everything the build compiles and links is for that CPU.
    private static final boolean X86_64 = System.getProperty("os.arch", "").contains("x86_64");
    private static final String TRIPLE = X86_64 ? "x86_64-linux-android" : "aarch64-linux-android";
    private static final String PLATFORM = TRIPLE + "33";

    private DeviceBuild() {}

    static File tool(Context context, String name) {
        return new File(context.getApplicationInfo().nativeLibraryDir, "lib" + name + ".so");
    }

    static boolean installed(Context context) { return context.getPackageName().endsWith(".device"); }

    static File log(Context context) { return new File(context.getFilesDir(), "device-build.log"); }

    private static Path work(Context context) {
        return context.getDir("recompile", Context.MODE_PRIVATE).toPath();
    }

    static File library(Context context) { return work(context).resolve("libmain.so").toFile(); }

    private static String kitId(Context context) {
        File apk = new File(context.getApplicationInfo().sourceDir);
        return apk.getPath() + ":" + apk.length() + ":" + apk.lastModified();
    }

    private static String inputId(Context context) throws IOException {
        String selection = imageSelection(context);
        String apk = kitId(context);
        if (!selection.isEmpty()) apk += ":" + selection;
        File disc = DeviceRecipe.identityFile(context);
        return apk + ":" + disc.length() + ":" + disc.lastModified();
    }

    private static String readText(Path file) throws IOException {
        return new String(Files.readAllBytes(file), StandardCharsets.UTF_8);
    }

    private static void writeText(Path file, String contents) throws IOException {
        Files.write(file, contents.getBytes(StandardCharsets.UTF_8));
    }

    static boolean ready(Context context) {
        if (!installed(context)) return true;
        try {
            File built = library(context);
            return DeviceRecipe.identityFile(context).exists() && built.isFile() && built.length() > 0 &&
                   readText(work(context).resolve("complete")).equals(inputId(context));
        } catch (IOException e) {
            return false;
        }
    }

    private static boolean kitComplete(Path kit) {
        return presentFile(kit.resolve("runtime.a")) && presentFile(kit.resolve("builtins.a")) &&
               presentFile(kit.resolve("sysroot/usr/lib").resolve(TRIPLE).resolve("33/crtbegin_so.o")) &&
               Files.isDirectory(kit.resolve("sysroot/usr/include/c++/v1")) &&
               Files.isDirectory(kit.resolve("clang/include")) && Files.isDirectory(kit.resolve("include"));
    }

    private static boolean presentFile(Path path) {
        File file = path.toFile();
        return file.isFile() && file.length() > 0;
    }

    private static void unpack(Context context, Path kit) throws IOException {
        Path marker = kit.resolve("apk-version");
        String version = kitId(context);
        if (presentFile(marker) && readText(marker).equals(version) && kitComplete(kit)) return;
        // An interrupted extraction or an APK update can leave files the new kit no longer supplies.
        clearTree(kit);
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(
                context.getAssets().open("device-kit.zip")))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                Path output = kit.resolve(entry.getName()).normalize();
                if (!output.startsWith(kit) || output.equals(marker) || output.equals(kit))
                    throw new IOException("Invalid path in the compiler kit");
                if (entry.isDirectory()) Files.createDirectories(output);
                else {
                    Files.createDirectories(output.getParent());
                    Files.copy(zip, output, StandardCopyOption.REPLACE_EXISTING);
                }
            }
        }
        if (!kitComplete(kit)) throw new IOException("The compiler kit is incomplete. Reinstall the app.");
        writeText(marker, version);
    }

    static void run(Context context, Path directory, String stage, List<String> args)
            throws IOException, InterruptedException {
        // The self-test APK runs each program under its tracer (selftest-trace.c): a call the system
        // call filter refuses is named in the log.
        File tracer = tool(context, "qilin_trace");
        if (BuildConfig.DEBUG && tracer.exists()) {
            List<String> traced = new ArrayList<>(args);
            traced.add(0, tracer.getPath());
            args = traced;
        }
        ProcessBuilder process = new ProcessBuilder(args);
        process.directory(directory.toFile());
        process.environment().put("TMPDIR", directory.toString());
        // An app has no home folder; zig's compiler wants one, and its caches, somewhere it can write.
        String home = context.getFilesDir().getPath();
        process.environment().put("HOME", home);
        process.environment().put("ZIG_GLOBAL_CACHE_DIR", home + "/zig-cache");
        process.environment().put("ZIG_LOCAL_CACHE_DIR", home + "/zig-cache");
        process.redirectErrorStream(true);
        process.redirectOutput(ProcessBuilder.Redirect.appendTo(log(context)));
        Files.write(log(context).toPath(), ("\n" + stage + "\n").getBytes(StandardCharsets.UTF_8),
            StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        Process child;
        try {
            child = process.start();
        } catch (IOException e) {
            throw new IOException(stage + " could not start: " + e.getMessage(), e);
        }
        try {
            int code = child.waitFor();
            if (code == 128 + 9) throw new KilledException();
            if (code != 0) {
                // (The compiler says why in the log only: a full device looked like a fault in the game.)
                if (logTail(context).contains("No space left on device")) throw new IOException("No space left on device");
                throw new IOException(stage + " failed (" + code + "). See the build log.");
            }
        } catch (InterruptedException e) {
            child.destroyForcibly();
            // Keep the job directory and lock until the native process has actually stopped.
            for (;;) {
                try {
                    child.waitFor();
                    break;
                } catch (InterruptedException repeated) {
                    e.addSuppressed(repeated);
                }
            }
            Thread.currentThread().interrupt();
            throw e;
        }
    }

    private static String logTail(Context context) {
        try (RandomAccessFile file = new RandomAccessFile(log(context), "r")) {
            byte[] end = new byte[(int) Math.min(file.length(), 16384)];
            file.seek(file.length() - end.length);
            file.readFully(end);
            return new String(end, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    // The recompiler, with what it said as the error: `identify`'s message, or an error's line. The player was
    // only told "Disc check failed (3). See the build log." for another game's or release's disc.
    static void runQilin(Context context, Path directory, String stage, List<String> args)
            throws IOException, InterruptedException {
        try {
            run(context, directory, stage, args);
        } catch (IOException e) {
            String said = lastWords(context, stage);
            throw said.isEmpty() ? e : new IOException(said, e);
        }
    }

    private static String lastWords(Context context, String stage) {
        try {
            String said = "";
            for (String line : readText(log(context).toPath()).split("\n")) {
                if (line.equals(stage)) said = "";  // (an earlier run's)
                else if (line.startsWith("{")) said = new JSONObject(line).optString("message", said);
                else if (line.startsWith("qilin: error: ")) said = line.substring("qilin: error: ".length());
            }
            return said;
        } catch (IOException | JSONException e) {
            return "";
        }
    }

    static void checkDisc(Context context, File disc) throws IOException, InterruptedException {
        DeviceRecipe.checkDisc(context, work(context), disc);
    }

    static void extractDisc(Context context, File image, File folder) throws IOException, InterruptedException {
        DeviceRecipe.extract(context, work(context), image, folder);
    }

    interface LockedOperation {
        void run() throws IOException, InterruptedException;
    }

    private static void withBuildLock(Path root, LockedOperation operation) throws IOException, InterruptedException {
        try (FileChannel channel = FileChannel.open(root.resolve("build.lock"),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE);
             FileLock lock = channel.tryLock()) {
            if (lock == null) throw new IOException("A build or game import is already running.");
            operation.run();
        } catch (OverlappingFileLockException e) {
            throw new IOException("A build or game import is already running.", e);
        }
    }

    private static String imageSelection(Context context) throws IOException {
        try {
            String selection = readText(work(context).resolve("image-selection"));
            if (!selection.matches("[01]:[0-9a-f-]{36}")) throw new IOException("Invalid imported game selection.");
            return selection;
        } catch (NoSuchFileException e) {
            return "";  // An image installed before imports used two destinations.
        }
    }

    private static Path imagePath(File original, String selection) {
        Path primary = original.toPath();
        return selection.startsWith("1:") ? primary.resolveSibling(".qilin-alternate").resolve(primary.getFileName()) : primary;
    }

    static File importedImage(Context context, File original) {
        try {
            return imagePath(original, imageSelection(context)).toFile();
        } catch (IOException e) {
            Log.w("QilinImport", "Cannot read the imported game selection", e);
            return work(context).resolve("unavailable-image").toFile();
        }
    }

    interface ImportCopy {
        void copy(File temporary) throws IOException, InterruptedException;
    }

    static void remove(File file) throws IOException { clearTree(file.toPath()); }

    static void emptyFolder(File folder) throws IOException {
        remove(folder);
        Files.createDirectories(folder.toPath());
    }

    // What an import or a build that Android ended with the app left behind.
    private static List<Path> leftovers(Context context, File original) throws IOException {
        Path root = work(context);
        String selection = imageSelection(context);
        Path unused = imagePath(original, (selection.startsWith("1:") ? "0:" : "1:"));
        List<Path> all = new ArrayList<>(List.of(root.resolve("job"), root.resolve("selftest"), root.resolve("image-selection.pending"), unused));
        for (Path side : List.of(unused, imagePath(original, selection)))
            for (String name : List.of(STAGED_GAME, IMAGE_COPY, "disc.importing.iso"))  // (the last: an older version's)
                all.add(side.resolveSibling(name));
        all.removeIf(file -> Files.notExists(file, LinkOption.NOFOLLOW_LINKS));
        return all;
    }

    static boolean hasLeftovers(Context context, File original) {
        try {
            return !leftovers(context, original).isEmpty();
        } catch (IOException e) {
            return false;
        }
    }

    static void removeLeftovers(Context context, File original) throws IOException, InterruptedException {
        withBuildLock(work(context), () -> {
            for (Path file : leftovers(context, original)) clearTree(file);
        });
    }

    static void importImage(Context context, File original, ImportCopy copy)
            throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            String selection = imageSelection(context);
            Path active = imagePath(original, selection);
            String nextSelection = (selection.startsWith("1:") ? "0:" : "1:") + UUID.randomUUID();
            Path next = imagePath(original, nextSelection);
            Path staged = next.resolveSibling(STAGED_GAME);
            Path receipt = root.resolve("image-selection.pending");
            Files.createDirectories(next.getParent());
            clearTree(staged);
            clearTree(next);
            writeText(log(context).toPath(), "Importing the game\n");

            boolean copied = false;
            try {
                copy.copy(staged.toFile());
                if (!Files.isDirectory(staged) && !presentFile(staged))
                    throw new IOException("The game copy is empty or missing.");
                Files.move(staged, next, StandardCopyOption.ATOMIC_MOVE);
                copied = true;
                writeText(receipt, nextSelection);
                Files.move(receipt, root.resolve("image-selection"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (IOException | InterruptedException | RuntimeException error) {
                discardFailedImport(staged, error);
                discardFailedImport(receipt, error);
                if (copied) discardFailedImport(next, error);
                throw error;
            }
            try {
                clearTree(active);
            } catch (IOException e) {
                Log.w("QilinImport", "Cannot remove the previous game copy", e);
            }
        });
    }

    private static void discardFailedImport(Path file, Exception failure) {
        try {
            clearTree(file);
        } catch (IOException error) {
            failure.addSuppressed(error);
        }
    }

    static void build(Context context, Consumer<String> progress) throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            if (!ready(context)) buildLocked(context, root, progress);
        });
    }

    private static void clearTree(Path root) throws IOException {
        if (Files.notExists(root, LinkOption.NOFOLLOW_LINKS)) return;
        Files.walkFileTree(root, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attributes) throws IOException {
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }

            @Override public FileVisitResult postVisitDirectory(Path directory, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(directory);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private static final class BuildJob implements AutoCloseable {
        private final Path stage;

        BuildJob(Path stage) throws IOException {
            clearTree(stage);
            this.stage = Files.createDirectory(stage);
        }

        @Override public void close() throws IOException {
            clearTree(stage);
        }
    }

    // How many files to compile at once: one takes up to 800 MB (games.sh's compile_memory_mb), and two of the
    // processor's cores stay free for the system.
    private static int compileJobs(Context context, int files) {
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        context.getSystemService(ActivityManager.class).getMemoryInfo(memory);
        long room = Math.min(memory.availMem / (800L << 20), Runtime.getRuntime().availableProcessors() - 2);
        return (int) Math.max(1, Math.min(room, files));
    }

    // Runs every compile, several at once; the first that fails stops the rest. Those Android ended for want of
    // memory run again, one at a time.
    private static void compileAll(Context context, Path stage, List<List<String>> compiles, Consumer<String> progress)
            throws IOException, InterruptedException {
        int jobs = compileJobs(context, compiles.size());
        List<List<String>> killed = compilePass(context, stage, compiles, jobs, compiles.size(), progress);
        if (!killed.isEmpty() && jobs > 1) killed = compilePass(context, stage, killed, 1, compiles.size(), progress);
        if (!killed.isEmpty()) throw new KilledException();
    }

    // The compiles in `compiles` that were ended by Android; `total` files in all, the others done.
    private static List<List<String>> compilePass(Context context, Path stage, List<List<String>> compiles, int jobs, int total,
            Consumer<String> progress) throws IOException, InterruptedException {
        List<List<String>> killed = new ArrayList<>();
        ExecutorService pool = Executors.newFixedThreadPool(jobs);
        try {
            ExecutorCompletionService<List<String>> finished = new ExecutorCompletionService<>(pool);
            for (List<String> compile : compiles) {
                finished.submit(() -> {
                    try {
                        run(context, stage, "Native compilation", compile);
                        return null;
                    } catch (KilledException e) {
                        return compile;
                    }
                });
            }
            for (int done = 0; done < compiles.size(); ++done) {
                progress.accept("Compiling: " + (total - compiles.size() + done - killed.size()) + " of " + total + " files done…");
                try {
                    List<String> again = finished.take().get();
                    if (again != null) killed.add(again);
                } catch (ExecutionException e) {
                    Throwable cause = e.getCause();
                    if (cause instanceof IOException) throw (IOException) cause;
                    if (cause instanceof InterruptedException) throw (InterruptedException) cause;
                    throw new IOException("Native compilation failed: " + cause, cause);
                }
            }
        } finally {
            // The compilers still running stop (run() ends them) before the folder they write to goes.
            pool.shutdownNow();
            boolean interrupted = false;
            while (!pool.isTerminated()) {
                try {
                    pool.awaitTermination(1, TimeUnit.MINUTES);
                } catch (InterruptedException e) {
                    interrupted = true;
                }
            }
            if (interrupted) Thread.currentThread().interrupt();
        }
        return killed;
    }

    // The sources compiled and linked with the runtime into libmain.so in the stage folder: the same
    // steps for the game's generated code and for the self-test.
    private static Path compileAndLink(Context context, Path kit, Path stage, Path generated, List<Path> sources,
            Consumer<String> progress) throws IOException, InterruptedException {
        String clang = tool(context, "qilin_clang").getPath();
        Path include = kit.resolve("sysroot/usr/include");
        List<String> objects = new ArrayList<>();
        List<List<String>> compiles = new ArrayList<>();
        for (int i = 0; i < sources.size(); ++i) {
            Path source = sources.get(i);
            String object = stage.resolve("chunk-" + i + ".o").toString();
            List<String> compile = new ArrayList<>(List.of(clang, "clang", "--target=" + PLATFORM,
                "-std=c++23", "-O2", "-DNDEBUG", "-fPIC", "-ffp-contract=off", "-w", "-nostdinc",
                "-isystem", include.resolve("c++/v1").toString(),
                "-isystem", kit.resolve("clang/include").toString(),
                "-isystem", include.resolve(TRIPLE).toString(), "-isystem", include.toString(),
                "-I", kit.resolve("include").toString(), "-I", generated.toString()));
            compile.addAll(DeviceRecipe.compilerFlags());
            compile.addAll(List.of("-c", source.toString(), "-o", object));
            compiles.add(compile);
            objects.add(object);
        }
        compileAll(context, stage, compiles, progress);
        progress.accept("Linking the game runtime…");
        Path abiLib = kit.resolve("sysroot/usr/lib").resolve(TRIPLE);
        Path apiLib = abiLib.resolve("33");
        Path output = stage.resolve("libmain.so");
        List<String> link = new ArrayList<>(List.of(clang, "ld.lld", "-m", X86_64 ? "elf_x86_64" : "aarch64linux",
            "-shared", "--no-undefined", "--eh-frame-hdr"));
        if (!X86_64) link.add("--fix-cortex-a53-843419");
        link.addAll(List.of("-z", "now", "-z", "relro", "-z", "max-page-size=16384", "-soname", "libmain.so",
            "-o", output.toString(), apiLib.resolve("crtbegin_so.o").toString()));
        link.addAll(objects);
        link.addAll(List.of("--whole-archive", kit.resolve("runtime.a").toString(),
            "--no-whole-archive", "-L" + apiLib, "-L" + abiLib,
            "-landroid", "-llog", "-lOpenSLES", "--start-group", "-l:libc++_static.a",
            "-l:libc++abi.a", "-l:libunwind.a", kit.resolve("builtins.a").toString(),
            "--end-group", "-ldl", "-lm", "-lc", apiLib.resolve("crtend_so.o").toString()));
        run(context, stage, "Native linker", link);
        return output;
    }

    // The toolchain on this device, end to end, on a program that isn't the game: the recompiler and
    // the compiler started from this app's process (Android's system call filter applies to it, not
    // to a debugging shell's), then the kit's stand-in for the generated code (link_check.cpp, which
    // CI also links) compiled and linked with the runtime as a build does it. CI runs it in an
    // emulator (a debug APK, LauncherActivity's qilin.selftest extra); no game data is needed.
    static void selfTest(Context context, Consumer<String> progress) throws IOException, InterruptedException {
        Path root = work(context);
        withBuildLock(root, () -> {
            writeText(log(context).toPath(), "Self-test\n");
            Path kit = root.resolve("kit");
            unpack(context, kit);
            try (BuildJob job = new BuildJob(root.resolve("selftest"))) {
                run(context, job.stage, "Self-test compiler version", List.of(tool(context, "qilin_clang").getPath(), "version"));
                run(context, job.stage, "Self-test recompiler version", List.of(tool(context, "qilin_lift").getPath(), "--version"));
                Path generated = Files.createDirectory(job.stage.resolve("generated"));
                Path source = generated.resolve("link_check.cpp");
                Files.copy(kit.resolve("selftest/link_check.cpp"), source);
                Path output = compileAndLink(context, kit, job.stage, generated, List.of(source), progress);
                if (Files.size(output) == 0) throw new IOException("The self-test linked an empty library.");
            }
        });
    }

    private static void buildLocked(Context context, Path root, Consumer<String> progress)
            throws IOException, InterruptedException {
        Path kit = root.resolve("kit");
        Path done = root.resolve("complete");
        String input = inputId(context);
        writeText(log(context).toPath(), "Preparing the game on this device\n");
        File disc = DeviceRecipe.input(context);
        progress.accept("Checking your game image…");
        checkDisc(context, disc);
        progress.accept("Preparing compiler files…");
        unpack(context, kit);
        try (BuildJob job = new BuildJob(root.resolve("job"))) {
            Path stage = job.stage;
            Path generated = Files.createDirectory(stage.resolve("generated"));
            progress.accept("Recompiling your game image…");
            DeviceRecipe.generate(context, disc, kit, stage, generated);
            List<Path> sources;
            try (Stream<Path> entries = Files.walk(generated)) {
                sources = entries.filter(file -> file.toString().endsWith(".cpp")).sorted()
                    .collect(Collectors.toList());
            }
            if (sources.size() < 2) throw new IOException("The recompiler did not generate game code.");
            Path output = compileAndLink(context, kit, stage, generated, sources, progress);
            if (!input.equals(inputId(context))) throw new IOException("The game image changed during compilation.");
            if (Files.size(output) == 0 || !output.toFile().setReadOnly())
                throw new IOException("Could not make the game runtime read-only.");
            Path receipt = stage.resolve("complete");
            writeText(receipt, input);
            Files.deleteIfExists(done);
            Files.move(output, library(context).toPath(), StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE);
            Files.move(receipt, done, StandardCopyOption.ATOMIC_MOVE);
        }
    }
}
