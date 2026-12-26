package io.github.qilin1066.roadrage;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

// The Android app's imports and builds, on a PC with no Android: DeviceBuildTest <empty folder>
// (tools/tests/android/run.sh). The recompiler and the compiler are FakeTools.
final class DeviceBuildTest {
    private static final class Pc extends Device {
        String version = "1";
        long memory = 8L << 30, space = 1L << 40, asked;
        private byte[] kit;

        Pc(Path root) throws IOException {
            super(Files.createDirectories(root.resolve("files")).toFile(), root.resolve("recompile"), root.resolve("shared"));
            bring("", "");
        }

        // The app's kit, with another compiler or another header than the last.
        void bring(String compiler, String header) throws IOException {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
                List<String> names = new ArrayList<>(List.of("runtime.a", "builtins.a", "compiler-id", "sysroot/usr/lib/aarch64-linux-android/33/crtbegin_so.o",
                    "sysroot/usr/include/c++/v1/vector", "clang/include/x.h", "include/guest.hpp"));
                for (Game game : Game.ALL) names.add("runners/" + game.key + ".a");
                for (String name : names) {
                    zip.putNextEntry(new ZipEntry(name));
                    zip.write(1);
                    zip.write((name.equals("compiler-id") ? compiler : name.startsWith("include/") ? header : "").getBytes());
                    zip.closeEntry();
                }
            }
            kit = bytes.toByteArray();
        }

        private List<String> tool() {
            return List.of(Path.of(System.getProperty("java.home"), "bin", "java").toString(), "-Xshare:auto", "-XX:TieredStopAtLevel=1", "-Dqilin.ends=" + files,
                "-cp", System.getProperty("java.class.path"), "io.github.qilin1066.roadrage.FakeTools");
        }
        @Override String appId() { return version; }
        @Override List<String> clang() { return tool(); }
        @Override List<String> qilin() { return tool(); }
        @Override InputStream openKit() { return new ByteArrayInputStream(kit); }
        @Override long freeMemory() { return memory; }
        @Override long freeSpace(Path folder) { return space; }
        @Override void makeRoom(Path folder, long bytes) { asked = bytes; }
    }

    private interface Doing {
        void run() throws Exception;
    }
    private static String refused(Doing doing) throws Exception {
        try {
            doing.run();
            return "";
        } catch (IOException e) {
            return e.getMessage();
        }
    }

    private static boolean refusedOrStopped(Doing doing) throws Exception {
        try {
            return !refused(doing).isEmpty();
        } catch (InterruptedException e) {
            return true;
        }
    }

    private static Path disc(Path folder, String game) throws IOException {
        Files.createDirectories(folder.resolve("art"));
        Files.writeString(folder.resolve("default.xbe"), game);
        return folder;
    }

    private static Game add(Device device, String game) throws Exception {
        return DeviceBuild.importDisc(device, (staged, probe) -> disc(staged.toPath(), game), text -> {});
    }

    private static Game image(Device device, Path root, byte[] bytes) throws Exception {
        Path file = Files.write(root.resolve("chosen.bin"), bytes);
        try (FileChannel channel = FileChannel.open(file)) {
            return Importer.image(device, List.of(channel), text -> {});
        }
    }

    private static int compiled(Device device) throws IOException {
        return Files.readString(device.log().toPath()).split("Native compilation", -1).length - 1;
    }

    private static void same(String what, Object got, Object want) { SaveBackupTest.same(what, got, want); }

    private static void ends(Device device, String step, int times) throws IOException {
        Files.writeString(device.files.toPath().resolve(step + ".ends"), String.valueOf(times));
    }

    public static void main(String[] arguments) throws Exception {
        System.setProperty("qilin.pause", "1");  // (before DeviceBuild is first used)
        Path root = Files.createDirectories(Path.of(arguments[0]));
        Game rage = Game.ROAD_RAGE, pal = Game.find("hit-and-run"), usa = Game.find("hit-and-run-usa"), summit = Game.find("dark-summit");

        // The app as it was with Road Rage alone: its disc, its build and its saves are where they were.
        Pc device = new Pc(root);
        String selection = "1:01234567-89ab-cdef-0123-456789abcdef";
        Path old = disc(root.resolve("shared/.qilin-alternate/disc"), "roadrage");
        Files.createDirectories(device.recompile);
        Files.writeString(device.recompile.resolve("image-selection"), selection);
        Files.writeString(device.recompile.resolve("libmain.so"), "built before");
        File xbe = old.resolve("default.xbe").toFile();
        Files.writeString(device.recompile.resolve("complete"), "1:" + selection + ":" + xbe.length() + ":" + xbe.lastModified()
            + ":" + "built before".length());
        same("Road Rage found after the update", DeviceBuild.games(device), List.of(rage));
        same("its disc", DeviceBuild.disc(device, rage), old.toFile());
        same("the same version's build", DeviceBuild.ready(device, rage), true);
        Files.writeString(device.recompile.resolve("libmain.so"), "built");
        same("one cut short as the battery ended", DeviceBuild.ready(device, rage), false);
        Files.writeString(device.recompile.resolve("libmain.so"), "built before");
        same("its saves", rage.data(device.files), new File(device.files, "qilin/roadrage"));
        device.version = "2";
        same("the new version builds it again", DeviceBuild.ready(device, rage), false);
        Files.createDirectories(root.resolve("shared/.qilin-alternate/disc.importing.image"));
        same("an old version's unfinished copy", DeviceBuild.hasLeftovers(device), true);
        DeviceBuild.removeLeftovers(device);
        same("removed", DeviceBuild.hasLeftovers(device), false);
        DeviceBuild.build(device, rage, text -> {});
        same("built again", DeviceBuild.ready(device, rage), true);

        // Others beside it, each from its disc alone, and each linked with its own start-up.
        same("Hit & Run PAL", add(device, "hit-and-run"), pal);
        same("Hit & Run USA", add(device, "hit-and-run-usa"), usa);
        same("all three", DeviceBuild.games(device), List.of(rage, pal, usa));
        same("one releases' saves for both", pal.data(device.files), usa.data(device.files));
        same("a log each", pal.log(device.files).equals(usa.log(device.files)), false);
        DeviceBuild.build(device, pal, text -> {});
        same("built", DeviceBuild.ready(device, pal), true);
        same("the other release isn't", DeviceBuild.ready(device, usa), false);
        same("Road Rage still is", DeviceBuild.ready(device, rage), true);
        String linked = Files.readString(DeviceBuild.library(device, pal).toPath()).replace('\\', '/');
        same("its own start-up", linked.contains("/runners/hit-and-run.a") && !linked.contains("/runners/roadrage.a"), true);
        same("Road Rage's", Files.readString(DeviceBuild.library(device, rage).toPath()).replace('\\', '/').contains("/runners/roadrage.a"), true);

        // The same game again: the build is out of date, and the first copy is gone.
        File before = DeviceBuild.disc(device, pal);
        add(device, "hit-and-run");
        same("one copy of its disc", before.exists() || !DeviceBuild.disc(device, pal).exists(), false);
        same("to be built again", DeviceBuild.ready(device, pal), false);

        // Discs that can't be used: said in the recompiler's words, nothing left, the games here untouched.
        same("another game", refused(() -> add(device, "Halo")), "This is Halo, not a game that can be built here.");
        same("an incomplete one", refused(() -> DeviceBuild.importDisc(device, (staged, probe) ->
            Files.writeString(Files.createDirectories(staged.toPath()).resolve("default.xbe"), "scarface"), text -> {})), "no art folder");
        same("nothing left", DeviceBuild.hasLeftovers(device), false);
        same("the games stay", DeviceBuild.games(device), List.of(rage, pal, usa));

        // From an image: which game, and whether there's room, before anything of it is copied.
        same("an image", image(device, root, DiscImageTest.disc("dark-summit".getBytes())), summit);
        same("its default.xbe, in the disc's own capitals", DeviceBuild.imported(device, summit), true);
        same("another game's image", refused(() -> image(device, root, DiscImageTest.disc("Halo".getBytes()))),
            "This is Halo, not a game that can be built here.");
        same("not a disc", refused(() -> image(device, root, "PK".getBytes())), "a zip archive: unpack it");
        same("room asked for before the disc is copied", device.asked > 0, true);
        device.asked = 0;
        device.space = 1000;
        same("no room for the disc", refused(() -> image(device, root, DiscImageTest.disc("scarface".getBytes())))
            .startsWith("The disc's files need 1 MB of free space on this device, and 1 MB are free."), true);
        same("no room for the build", refused(() -> DeviceBuild.build(device, summit, text -> {})).startsWith("Building Dark Summit (USA) needs 250 MB"), true);
        same("none asked for where there isn't enough", device.asked, 0L);
        device.space = 1L << 40;

        // How many compile at once goes by the game: the bigger ones' files take more memory.
        device.memory = 900L << 20;
        int cores = Math.max(1, Runtime.getRuntime().availableProcessors() - 2);
        same("Road Rage's compiles", DeviceBuild.compileJobs(device, rage, 60), Math.min(2, cores));
        same("Scarface's", DeviceBuild.compileJobs(device, Game.find("scarface"), 60), Math.min(2, cores));

        // What was compiled is kept: a build that was stopped goes on, and after an update only the link is new.
        // (One stopped while the compiler's files are unpacked stops there, not when they all are.)
        Files.delete(device.recompile.resolve("kit/apk-version"));
        Thread.currentThread().interrupt();
        same("stopped", refusedOrStopped(() -> DeviceBuild.build(device, summit, text -> {})), true);
        same("the interrupt is still there", Thread.interrupted(), true);
        same("not built", DeviceBuild.ready(device, summit), false);
        DeviceBuild.build(device, summit, text -> {});
        same("compiled", compiled(device), 2);
        device.version = "3";
        DeviceBuild.library(device, summit).setWritable(true);  // (Windows keeps a read-only file)
        DeviceBuild.build(device, summit, text -> {});
        same("built by the new version", DeviceBuild.ready(device, summit), true);
        same("nothing compiled again", compiled(device), 0);
        Path objects = summit.work(device.recompile).resolve("objects");
        try (java.util.stream.Stream<Path> files = Files.list(objects)) { Files.delete(files.findFirst().get()); }
        Files.writeString(objects.resolve("old.o"), "of code that has changed");
        device.version = "4";
        DeviceBuild.library(device, summit).setWritable(true);
        DeviceBuild.build(device, summit, text -> {});
        same("only the one missing", compiled(device), 1);
        same("those no longer used gone", objects.toFile().list().length, 2);
        // Never for another header or another compiler: all of it is compiled again then.
        for (List<String> brought : List.of(List.of("", "another"), List.of("another", "another"))) {
            device.bring(brought.get(0), brought.get(1));
            device.version += "+";
            DeviceBuild.library(device, summit).setWritable(true);
            DeviceBuild.build(device, summit, text -> {});
            same("all compiled for " + brought, compiled(device), 2);
        }

        Files.writeString(DeviceBuild.disc(device, usa).toPath().resolve("bad"), "");
        same("why a build failed", refused(() -> DeviceBuild.build(device, usa, text -> {})), "it can't be lifted");

        // A program Android ended for memory is started again, twice at most, with nothing left of what it had begun.
        for (String step : List.of("lift", "ld.lld")) {
            device.version += "+";
            DeviceBuild.library(device, summit).setWritable(true);
            ends(device, step, 2);
            DeviceBuild.build(device, summit, text -> {});
            same(step + " ended twice", DeviceBuild.ready(device, summit), true);
            same("nothing of the half", Files.readString(DeviceBuild.library(device, summit).toPath()).equals("half"), false);
            device.version += "+";
            DeviceBuild.library(device, summit).setWritable(true);
            ends(device, step, 3);
            same(step + " ended each time", refused(() -> DeviceBuild.build(device, summit, text -> {})).contains("memory runs short"), true);
            same("three starts", Files.readString(device.files.toPath().resolve(step + ".ends")), "0");
            DeviceBuild.build(device, summit, text -> {});
            same("then built", DeviceBuild.ready(device, summit), true);
            same("with what was compiled", compiled(device), 0);
        }
        same("no part of a half", summit.work(device.recompile).resolve("objects").toFile().list().length, 2);

        // Removing one: its files go, its saves and the other games stay.
        Path save = rage.data(device.files).toPath().resolve("partition1/x");
        Files.createDirectories(save.getParent());
        Files.writeString(save, "saved");
        for (Game game : List.of(rage, pal)) DeviceBuild.library(device, game).setWritable(true);  // (Windows keeps a read-only file)
        DeviceBuild.removeGame(device, rage);
        same("removed", DeviceBuild.games(device), List.of(pal, usa, summit));
        same("its disc gone", old.toFile().exists() || DeviceBuild.disc(device, rage).exists(), false);
        same("its build gone", DeviceBuild.library(device, rage).exists(), false);
        same("its saves stay", Files.readString(save), "saved");
        DeviceBuild.build(device, pal, text -> {});
        same("the others can be built", DeviceBuild.ready(device, pal), true);
        same("and it can come back", add(device, "roadrage"), rage);
        System.out.println("DeviceBuild: ok");
    }
}
