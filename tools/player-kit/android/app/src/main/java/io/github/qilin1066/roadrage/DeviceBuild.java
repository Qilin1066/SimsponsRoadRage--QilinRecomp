package io.github.qilin1066.roadrage;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InterruptedIOException;
import java.io.RandomAccessFile;
import java.math.BigInteger;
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
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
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

final class DeviceBuild {
    // Beside the imported games while one is made: what is needed to know which it is, and the new game's folder.
    private static final String IMAGE_COPY = "disc.importing.image";
    private static final String STAGED_GAME = "disc.importing";

    private static final String FULL = "No space left on device";

    // A program Android ended (SIGKILL), which it does when memory runs short.
    private static final class KilledException extends IOException {
        private static final long serialVersionUID = 1;
        KilledException() {
            super("Android stopped the compiler, which it does when memory runs short. Close your other apps, then tap Build game again: what is compiled already is kept.");
        }
    }

    // The CPU the app's libraries were installed for: ARM64 on a phone, x86_64 in CI's emulator
    // (the self-test APK). Everything the build compiles and links is for that CPU.
    private static final boolean X86_64 = System.getProperty("os.arch", "").contains("x86_64");
    private static final String TRIPLE = X86_64 ? "x86_64-linux-android" : "aarch64-linux-android";
    private static final String PLATFORM = TRIPLE + "33";

    private DeviceBuild() {}

    private static File library(Path work) { return work.resolve("libmain.so").toFile(); }
    static File library(Device device, Game game) { return library(game.work(device.recompile)); }

    private static String inputId(Device device, Game game) throws IOException {
        String selection = selection(device, game);
        String id = device.appId();
        if (!selection.isEmpty()) id += ":" + selection;
        File xbe = executable(disc(device, game));
        return id + ":" + xbe.length() + ":" + xbe.lastModified();
    }

    // The disc's program (default.xbe), whatever its case.
    private static File executable(File folder) {
        String[] names = folder.list();
        if (names != null)
            for (String program : DiscImage.PROGRAMS)
                for (String name : names)
                    if (name.equalsIgnoreCase(program)) return new File(folder, name);
        return new File(folder, "default.xbe");
    }

    private static String readText(Path file) throws IOException {
        return new String(Files.readAllBytes(file), StandardCharsets.UTF_8);
    }

    private static void writeText(Path file, String contents) throws IOException {
        Files.write(file, contents.getBytes(StandardCharsets.UTF_8));
    }

    // On the storage itself, not only in memory: a phone whose battery ends then still has it.
    private static void toStorage(Path file) throws IOException {
        try (FileChannel written = FileChannel.open(file, StandardOpenOption.WRITE)) {
            written.force(true);
        }
    }

    // Everything in a copy of the game.
    private static void allToStorage(Path root) throws IOException {
        List<Path> files;
        try (Stream<Path> all = Files.walk(root)) {
            files = all.filter(Files::isRegularFile).collect(Collectors.toList());
        }
        for (Path file : files) toStorage(file);
    }

    // What `complete` says: what the library was made from, and its size. One cut short (the battery ended just after
    // the build) counted as built, and the game ended as it started.
    private static String receipt(String input, File library) { return input + ":" + library.length(); }

    // The game's disc is here, and it was built from that disc by this version of the app.
    static boolean ready(Device device, Game game) {
        try {
            File built = library(device, game);
            return imported(device, game) && built.isFile() && built.length() > 0 &&
                   readText(game.work(device.recompile).resolve("complete")).equals(receipt(inputId(device, game), built));
        } catch (IOException e) {
            return false;
        }
    }

    static boolean imported(Device device, Game game) { return executable(disc(device, game)).isFile(); }

    static List<Game> games(Device device) {
        return Game.ALL.stream().filter(game -> imported(device, game)).collect(Collectors.toList());
    }

    private static Path runner(Path kit, Game game) { return kit.resolve("runners").resolve(game.key + ".a"); }

    private static boolean kitComplete(Path kit) {
        for (Game game : Game.ALL)
            if (!presentFile(runner(kit, game))) return false;
        return presentFile(kit.resolve("runtime.a")) && presentFile(kit.resolve("builtins.a")) &&
               presentFile(kit.resolve("sysroot/usr/lib").resolve(TRIPLE).resolve("33/crtbegin_so.o")) &&
               Files.isDirectory(kit.resolve("sysroot/usr/include/c++/v1")) &&
               Files.isDirectory(kit.resolve("clang/include")) && Files.isDirectory(kit.resolve("include"));
    }

    private static boolean presentFile(Path path) {
        File file = path.toFile();
        return file.isFile() && file.length() > 0;
    }

    private static void unpack(Device device, Path kit) throws IOException {
        Path marker = kit.resolve("apk-version");
        String version = device.appId();
        if (presentFile(marker) && readText(marker).equals(version) && kitComplete(kit)) return;
        // An interrupted extraction or an APK update can leave files the new kit no longer supplies.
        clearTree(kit);
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(device.openKit()))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("Stopped.");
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

    static void run(Device device, Path directory, String stage, List<String> args) throws IOException, InterruptedException {
        int code = exec(device, directory, stage, args);
        if (code == 0) return;
        // (The compiler says why in the log only: a full device looked like a fault in the game.)
        if (logTail(device).contains(FULL)) throw new IOException(FULL);
        throw new IOException(stage + " failed (" + code + "). See the build log.");
    }

    private static int exec(Device device, Path directory, String stage, List<String> args) throws IOException, InterruptedException {
        ProcessBuilder process = new ProcessBuilder(device.traced(args));
        process.directory(directory.toFile());
        process.environment().put("TMPDIR", directory.toString());
        // An app has no home folder; zig's compiler wants one, and its caches, somewhere it can write.
        String home = device.files.getPath();
        process.environment().put("HOME", home);
        process.environment().put("ZIG_GLOBAL_CACHE_DIR", home + "/zig-cache");
        process.environment().put("ZIG_LOCAL_CACHE_DIR", home + "/zig-cache");
        process.redirectErrorStream(true);
        process.redirectOutput(ProcessBuilder.Redirect.appendTo(device.log()));
        Files.write(device.log().toPath(), ("\n" + stage + "\n").getBytes(StandardCharsets.UTF_8),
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
            return code;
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

    private interface Before { void run() throws IOException; }

    private static final int PAUSE = Integer.getInteger("qilin.pause", 5000);  // (shorter in tools/tests/android)

    // `run` for a step a build can't do without: one Android ended is started again a little later, twice at most.
    // `before` clears what the one before had begun to write.
    private static void runAgain(Device device, Path directory, String stage, List<String> args, Before before)
            throws IOException, InterruptedException {
        for (int left = 2;; --left) {
            before.run();
            try {
                run(device, directory, stage, args);
                return;
            } catch (KilledException e) {
                if (left == 0) throw e;
                Files.write(device.log().toPath(), (stage + ": ended by Android; again\n").getBytes(StandardCharsets.UTF_8), StandardOpenOption.APPEND);
                Thread.sleep(PAUSE);
            }
        }
    }

    // An empty folder for a program to write to.
    private static void emptyFolder(Path folder) throws IOException {
        clearTree(folder);
        Files.createDirectories(folder);
    }

    private static String logTail(Device device) {
        try (RandomAccessFile file = new RandomAccessFile(device.log(), "r")) {
            byte[] end = new byte[(int) Math.min(file.length(), 16384)];
            file.seek(file.length() - end.length);
            file.readFully(end);
            return new String(end, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    // The recompiler, with what it said as the error, not only "failed (1). See the build log."
    private static void runQilin(Device device, Path directory, String stage, Before before, String... args)
            throws IOException, InterruptedException {
        try {
            runAgain(device, directory, stage, qilin(device, args), before);
        } catch (IOException e) {
            String said = lastLine(device, stage, "qilin: error: ");
            throw said.isEmpty() ? e : new IOException(said, e);
        }
    }

    private static List<String> qilin(Device device, String... args) {
        List<String> all = new ArrayList<>(device.qilin());
        all.addAll(List.of(args));
        return all;
    }

    // The rest of the last line in the log starting with `start`, of the last run of `stage`.
    private static String lastLine(Device device, String stage, String start) throws IOException {
        String found = "";
        for (String line : readText(device.log().toPath()).split("\r?\n")) {
            if (line.equals(stage)) found = "";
            else if (line.startsWith(start)) found = line.substring(start.length());
        }
        return found;
    }

    // Which of the games a disc is; `whole` where all of it is there, else its default.xbe alone (or an image) is
    // enough. Any other disc, or a release that can't be built, is refused with the recompiler's own words.
    private static Game identify(Device device, File input, boolean whole) throws IOException, InterruptedException {
        int code = exec(device, Files.createDirectories(device.recompile), "Disc check",
            qilin(device, "identify", input.getPath(), "--json", "--allow-disc-image"));
        Identity disc = new Identity("{" + lastLine(device, "Disc check", "{"));
        if (disc.game != null && (code == 0 || !whole)) return disc.game;
        throw new IOException(disc.message.isEmpty() ? "Disc check failed (" + code + "). See the build log." : disc.message);
    }

    static Game checkGame(Device device, File input) throws IOException, InterruptedException { return identify(device, input, false); }

    static void extract(Device device, File image, File folder) throws IOException, InterruptedException {
        runQilin(device, device.recompile, "Disc extraction", () -> clearTree(folder.toPath()), "extract", image.getPath(), "--out", folder.getPath());
    }

    // Said before gigabytes are copied or an hour's work is begun, not when the device is full.
    static void needSpace(Device device, Path folder, long bytes, String what) throws IOException {
        long free = device.freeSpace(folder);
        if (free > 0 && bytes > free)
            throw new IOException(what + " " + megabytes(bytes) + " of free space on this device, and " + megabytes(free) + " are free. "
                + "Free some, then try again. Removing a game you added here (its saves stay) frees its space.");
        try {
            device.makeRoom(folder, bytes);
        } catch (IOException | RuntimeException e) {
            device.warn("Android didn't make room", e);  // the copy itself says if the device fills
        }
    }

    private static String megabytes(long bytes) { return ((bytes + (1 << 20) - 1) >> 20) + " MB"; }

    interface LockedOperation {
        void run() throws IOException, InterruptedException;
    }

    private static void withBuildLock(Path root, LockedOperation operation) throws IOException, InterruptedException {
        try (FileChannel channel = FileChannel.open(root.resolve("build.lock"),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE);
             FileLock lock = channel.tryLock()) {
            if (lock == null) throw new IOException("A build or an import is already running.");
            operation.run();
        } catch (OverlappingFileLockException e) {
            throw new IOException("A build or an import is already running.", e);
        }
    }

    // Which of its two places a game's disc is in, and which import put it there.
    private static String selection(Device device, Game game) throws IOException {
        try {
            String selection = readText(game.work(device.recompile).resolve("image-selection"));
            if (!selection.matches("[01]:[0-9a-f-]{36}")) throw new IOException("Invalid imported game selection.");
            return selection;
        } catch (NoSuchFileException e) {
            return "";  // An image installed before imports used two destinations.
        }
    }

    private static Path discPath(Device device, Game game, String selection) {
        Path primary = game.disc(device.shared);
        return selection.startsWith("1:") ? primary.resolveSibling(".qilin-alternate").resolve(primary.getFileName()) : primary;
    }

    private static String other(String selection) { return selection.startsWith("1:") ? "0:" : "1:"; }

    static File disc(Device device, Game game) {
        try {
            return discPath(device, game, selection(device, game)).toFile();
        } catch (IOException e) {
            device.warn("Cannot read the imported game selection", e);
            return device.recompile.resolve("unavailable-image").toFile();
        }
    }

    interface ImportCopy {
        // The disc's files into the new folder `staged`; `probe` is a folder's path for what is needed meanwhile.
        void copy(File staged, File probe) throws IOException, InterruptedException;
    }

    static void remove(File file) throws IOException { clearTree(file.toPath()); }

    // What an import or a build that Android ended with the app left behind.
    private static List<Path> leftovers(Device device) throws IOException {
        List<Path> all = new ArrayList<>(List.of(device.recompile.resolve("job"), device.recompile.resolve("selftest")));
        // (Road Rage's two places too: versions that had no other game copied beside each.)
        for (Path folder : List.of(device.shared, device.shared.resolve(".qilin-alternate")))
            for (String name : List.of(STAGED_GAME, IMAGE_COPY, "disc.importing.iso")) all.add(folder.resolve(name));
        for (Game game : Game.ALL) {
            all.add(game.work(device.recompile).resolve("image-selection.pending"));
            all.add(discPath(device, game, other(selection(device, game))));
        }
        all.removeIf(file -> Files.notExists(file, LinkOption.NOFOLLOW_LINKS));
        return all;
    }

    static boolean hasLeftovers(Device device) {
        try {
            return !leftovers(device).isEmpty();
        } catch (IOException e) {
            return false;
        }
    }

    static void removeLeftovers(Device device) throws IOException, InterruptedException {
        withBuildLock(device.recompile, () -> {
            for (Path file : leftovers(device)) clearTree(file);
        });
    }

    // The game goes, its saves stay: they are in the data folder.
    static void removeGame(Device device, Game game) throws IOException, InterruptedException {
        withBuildLock(device.recompile, () -> {
            String selection = selection(device, game);
            Path work = game.work(device.recompile), disc = discPath(device, game, selection), going = device.shared.resolve(STAGED_GAME);
            // The disc's gigabytes under a name of what is left over first: ended here, the rest goes at the next start.
            clearTree(going);
            if (Files.exists(disc)) Files.move(disc, going, StandardCopyOption.ATOMIC_MOVE);
            for (Path file : List.of(work.resolve("complete"), work.resolve("libmain.so"), work.resolve("objects"), going,
                    discPath(device, game, other(selection)), work.resolve("image-selection")))
                clearTree(file);
        });
    }

    // A disc into the app as the game it is, beside the other games. One already here stays in use until its new
    // copy is whole and checked.
    static Game importDisc(Device device, ImportCopy copy, Consumer<String> progress) throws IOException, InterruptedException {
        Game[] added = { null };
        withBuildLock(Files.createDirectories(device.recompile), () -> {
            Path staged = Files.createDirectories(device.shared).resolve(STAGED_GAME), probe = device.shared.resolve(IMAGE_COPY);
            clearTree(staged);
            clearTree(probe);
            writeText(device.log().toPath(), "Importing a game\n");
            Path next = null, receipt = null;
            Game game;
            Path active;
            try {
                copy.copy(staged.toFile(), probe.toFile());
                clearTree(probe);
                progress.accept("Checking the disc…");
                game = identify(device, staged.toFile(), true);
                allToStorage(staged);  // before the copy in use now is removed
                String selection = selection(device, game);
                active = discPath(device, game, selection);
                String nextSelection = other(selection) + UUID.randomUUID();
                Path place = discPath(device, game, nextSelection), work = Files.createDirectories(game.work(device.recompile));
                Files.createDirectories(place.getParent());
                clearTree(place);
                next = place;
                Files.move(staged, place, StandardCopyOption.ATOMIC_MOVE);
                receipt = work.resolve("image-selection.pending");
                writeText(receipt, nextSelection);
                toStorage(receipt);
                Files.move(receipt, work.resolve("image-selection"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            } catch (IOException | InterruptedException | RuntimeException error) {
                for (Path left : Arrays.asList(staged, probe, receipt, next))
                    if (left != null) discardFailedImport(left, error);
                throw error;
            }
            added[0] = game;
            try {
                clearTree(active);
            } catch (IOException e) {
                device.warn("Cannot remove the previous game copy", e);
            }
        });
        return added[0];
    }

    private static void discardFailedImport(Path file, Exception failure) {
        try {
            clearTree(file);
        } catch (IOException error) {
            failure.addSuppressed(error);
        }
    }

    static void build(Device device, Game game, Consumer<String> progress) throws IOException, InterruptedException {
        withBuildLock(device.recompile, () -> {
            if (!ready(device, game)) buildLocked(device, game, progress);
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

    // How many files to compile at once: as many as the free memory holds, and two of the processor's cores stay free
    // for the system.
    static int compileJobs(Device device, Game game, int files) {
        long room = Math.min(device.freeMemory() / ((long) game.compileMemoryMb << 20), Runtime.getRuntime().availableProcessors() - 2);
        return (int) Math.max(1, Math.min(room, files));
    }

    private static final class Compile {
        final List<String> command;
        final Path made, object;  // where the compiler writes it, and where it is kept once whole

        Compile(List<String> command, Path made, Path object) {
            this.command = command;
            this.made = made;
            this.object = object;
        }
    }

    // Runs every compile, several at once; the first that fails stops the rest. Those Android ended for want of
    // memory run again, one at a time.
    private static void compileAll(Device device, Game game, Path stage, List<Compile> compiles, int total, Consumer<String> progress)
            throws IOException, InterruptedException {
        if (compiles.isEmpty()) return;
        int jobs = compileJobs(device, game, compiles.size());
        List<Compile> killed = compilePass(device, stage, compiles, jobs, total, progress);
        if (!killed.isEmpty() && jobs > 1) killed = compilePass(device, stage, killed, 1, total, progress);
        if (!killed.isEmpty()) throw new KilledException();
    }

    // The compiles in `compiles` that were ended by Android; `total` files in all, the others done.
    private static List<Compile> compilePass(Device device, Path stage, List<Compile> compiles, int jobs, int total,
            Consumer<String> progress) throws IOException, InterruptedException {
        List<Compile> killed = new ArrayList<>();
        ExecutorService pool = Executors.newFixedThreadPool(jobs);
        try {
            ExecutorCompletionService<Compile> finished = new ExecutorCompletionService<>(pool);
            for (Compile compile : compiles) {
                finished.submit(() -> {
                    try {
                        run(device, stage, "Native compilation", compile.command);
                        Files.move(compile.made, compile.object, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
                        return null;
                    } catch (KilledException e) {
                        return compile;
                    }
                });
            }
            for (int done = 0; done < compiles.size(); ++done) {
                progress.accept("Compiling: " + (total - compiles.size() + done - killed.size()) + " of " + total + " files done…");
                try {
                    Compile again = finished.take().get();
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

    static List<String> compileCommand(Device device, Path kit, Path generated, Path source, Path object) {
        Path include = kit.resolve("sysroot/usr/include");
        List<String> command = new ArrayList<>(device.clang());
        command.addAll(List.of("clang", "--target=" + PLATFORM,
            "-std=c++23", "-O2", "-DNDEBUG", "-fPIC", "-ffp-contract=off", "-w", "-nostdinc",
            "-isystem", include.resolve("c++/v1").toString(),
            "-isystem", kit.resolve("clang/include").toString(),
            "-isystem", include.resolve(TRIPLE).toString(), "-isystem", include.toString(),
            "-I", kit.resolve("include").toString(), "-I", generated.toString(), "-c", source.toString(), "-o", object.toString()));
        return command;
    }

    // Every object of the game's start-up (its own main) and of the runtime the games share, as CMakeLists.txt's
    // roadrage_kit_link_check links them.
    static List<String> linkCommand(Device device, Game game, Path kit, List<Path> objects, Path output) {
        Path abiLib = kit.resolve("sysroot/usr/lib").resolve(TRIPLE);
        Path apiLib = abiLib.resolve("33");
        List<String> link = new ArrayList<>(device.clang());
        link.addAll(List.of("ld.lld", "-m", X86_64 ? "elf_x86_64" : "aarch64linux", "-shared", "--no-undefined", "--eh-frame-hdr"));
        if (!X86_64) link.add("--fix-cortex-a53-843419");
        link.addAll(List.of("-z", "now", "-z", "relro", "-z", "max-page-size=16384", "-soname", "libmain.so",
            "-o", output.toString(), apiLib.resolve("crtbegin_so.o").toString()));
        for (Path object : objects) link.add(object.toString());
        link.addAll(List.of("--whole-archive", runner(kit, game).toString(), kit.resolve("runtime.a").toString(),
            "--no-whole-archive", "-L" + apiLib, "-L" + abiLib,
            "-landroid", "-llog", "-lOpenSLES", "--start-group", "-l:libc++_static.a",
            "-l:libc++abi.a", "-l:libunwind.a", kit.resolve("builtins.a").toString(),
            "--end-group", "-ldl", "-lm", "-lc", apiLib.resolve("crtend_so.o").toString()));
        return link;
    }

    // An object by what it is made from: the source, every header it may include, the compiler and its flags. One
    // made before (by a build that was stopped, or by an earlier version of the app) is used again.
    private static String objectName(MessageDigest common, Path source) throws IOException {
        try {
            MessageDigest all = (MessageDigest) common.clone();
            all.update(Files.readAllBytes(source));
            return String.format("%064x.o", new BigInteger(1, all.digest()));
        } catch (CloneNotSupportedException e) {
            throw new IOException(e);
        }
    }

    private static MessageDigest common(Device device, Path kit, Path generated) throws IOException {
        MessageDigest all;
        try {
            all = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        Path compiler = kit.resolve("compiler-id");  // package-android.py's
        all.update((presentFile(compiler) ? readText(compiler) : device.appId()).getBytes(StandardCharsets.UTF_8));
        Path none = new File("").toPath();
        List<String> flags = compileCommand(device, none, none, none, none);
        all.update(String.join("\n", flags.subList(device.clang().size(), flags.size())).getBytes(StandardCharsets.UTF_8));
        for (Path folder : List.of(kit.resolve("include"), generated)) {
            List<Path> headers;
            try (Stream<Path> entries = Files.walk(folder)) {
                headers = entries.filter(file -> file.toString().endsWith(".hpp")).sorted().collect(Collectors.toList());
            }
            for (Path header : headers) {
                all.update((folder.relativize(header) + ":" + Files.size(header) + "\n").getBytes(StandardCharsets.UTF_8));
                all.update(Files.readAllBytes(header));
            }
        }
        return all;
    }

    private static List<Path> compile(Device device, Game game, Path kit, Path stage, Path generated, List<Path> sources, Path kept,
            Consumer<String> progress) throws IOException, InterruptedException {
        MessageDigest common = common(device, kit, generated);
        Files.createDirectories(kept);
        List<Path> objects = new ArrayList<>();
        List<Compile> compiles = new ArrayList<>();
        for (Path source : sources) {
            Path made = stage.resolve("chunk-" + objects.size() + ".o"), object = kept.resolve(objectName(common, source));
            // (Two sources the same, which the link would refuse, aren't made: each holds its own functions.)
            objects.add(object);
            if (!presentFile(object)) compiles.add(new Compile(compileCommand(device, kit, generated, source, made), made, object));
        }
        compileAll(device, game, stage, compiles, sources.size(), progress);
        return objects;
    }

    // The toolchain on this device, end to end, on a program that isn't the game: the recompiler and
    // the compiler started from this app's process (Android's system call filter applies to it, not
    // to a debugging shell's), then the kit's stand-in for the generated code (link_check.cpp, which
    // CI also links) compiled, and linked for every game as a build does it. CI runs it in an
    // emulator (a debug APK, LauncherActivity's qilin.selftest extra); no game data is needed.
    static void selfTest(Device device, Consumer<String> progress) throws IOException, InterruptedException {
        Path root = Files.createDirectories(device.recompile);
        withBuildLock(root, () -> {
            writeText(device.log().toPath(), "Self-test\n");
            Path kit = root.resolve("kit");
            unpack(device, kit);
            try (BuildJob job = new BuildJob(root.resolve("selftest"))) {
                List<String> version = new ArrayList<>(device.clang());
                version.add("version");
                run(device, job.stage, "Self-test compiler version", version);
                run(device, job.stage, "Self-test recompiler version", qilin(device, "--version"));
                Path generated = Files.createDirectory(job.stage.resolve("generated"));
                Path source = generated.resolve("link_check.cpp");
                Files.copy(kit.resolve("selftest/link_check.cpp"), source);
                List<Path> objects = compile(device, Game.ROAD_RAGE, kit, job.stage, generated, List.of(source), job.stage.resolve("objects"), progress);
                for (Game game : Game.ALL) {
                    Path output = job.stage.resolve(game.key + ".so");
                    run(device, job.stage, "Self-test link: " + game, linkCommand(device, game, kit, objects, output));
                    if (Files.size(output) == 0) throw new IOException("The self-test linked an empty library for " + game + ".");
                    device.linked(game, output);
                }
            }
        });
    }

    private static void buildLocked(Device device, Game game, Consumer<String> progress) throws IOException, InterruptedException {
        Path kit = device.recompile.resolve("kit"), work = Files.createDirectories(game.work(device.recompile));
        Path done = work.resolve("complete");
        String input = inputId(device, game);
        writeText(device.log().toPath(), "Building " + game + " on this device\n");
        File disc = disc(device, game);
        // (Its folder first: found at the app's next start, it says that the build was cut off.)
        try (BuildJob job = new BuildJob(device.recompile.resolve("job"))) {
            progress.accept("Checking the disc of " + game + "…");
            Game found = identify(device, disc, true);
            if (found != game) throw new IOException("The disc added as " + game + " is now " + found + ". Add it again.");
            progress.accept("Preparing compiler files…");
            unpack(device, kit);
            needSpace(device, device.recompile, (long) game.buildSpaceMb << 20, "Building " + game + " needs");
            Path stage = job.stage;
            Path generated = Files.createDirectory(stage.resolve("generated"));
            progress.accept("Recompiling " + game + "…");
            List<String> lift = new ArrayList<>(List.of("lift", disc.getPath(), "--out", generated.toString()));
            lift.addAll(game.liftOptions());
            runQilin(device, stage, "Game recompiler", () -> emptyFolder(generated), lift.toArray(new String[0]));
            List<Path> sources;
            try (Stream<Path> entries = Files.walk(generated)) {
                sources = entries.filter(file -> file.toString().endsWith(".cpp")).sorted()
                    .collect(Collectors.toList());
            }
            if (sources.size() < 2) throw new IOException("The recompiler did not generate game code.");
            Path kept = work.resolve("objects");
            List<Path> objects = compile(device, game, kit, stage, generated, sources, kept, progress);
            progress.accept("Linking the game runtime…");
            Path output = stage.resolve("libmain.so");
            try {
                runAgain(device, stage, "Native linker", linkCommand(device, game, kit, objects, output), () -> Files.deleteIfExists(output));
            } catch (IOException e) {
                // One of them may be damaged: the next build makes them all again. (Not for want of memory or room.)
                if (!(e instanceof KilledException) && !FULL.equals(e.getMessage())) clearTree(kept);
                throw e;
            }
            if (!input.equals(inputId(device, game))) throw new IOException("The game image changed during compilation.");
            toStorage(output);  // (before it is read-only)
            if (Files.size(output) == 0 || !output.toFile().setReadOnly())
                throw new IOException("Could not make the game runtime read-only.");
            Path receipt = stage.resolve("complete");
            writeText(receipt, receipt(input, output.toFile()));
            toStorage(receipt);
            Files.deleteIfExists(done);
            Files.move(output, library(work).toPath(), StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE);
            Files.move(receipt, done, StandardCopyOption.ATOMIC_MOVE);
            try (Stream<Path> entries = Files.list(kept)) {
                for (Path object : entries.filter(file -> !objects.contains(file)).collect(Collectors.toList())) Files.delete(object);
            }
        }
    }
}
