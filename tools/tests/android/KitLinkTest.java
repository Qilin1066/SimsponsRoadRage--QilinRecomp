package io.github.qilin1066.roadrage;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Arrays;
import java.util.List;

// The app's own compile and link, with the kit its APK carries, run on a PC: zig's compiler for this PC makes the
// same ARM64 Android code the phone's does.
//   KitLinkTest <device-kit.zip> <empty folder> <zig, and its first arguments>...
// The self-test's library for each game goes to <folder>/libs/<game>.so, for check-android-libs.py. With
// -Dqilin=<this PC's qilin> -Ddisc=<extracted disc>, that game itself is built too, to libs/built-<game>.so.
final class KitLinkTest {
    public static void main(String[] arguments) throws Exception {
        Path root = Files.createDirectories(Path.of(arguments[1])).toAbsolutePath(), libs = Files.createDirectories(root.resolve("libs"));
        List<String> zig = Arrays.asList(arguments).subList(2, arguments.length);
        String java = Path.of(System.getProperty("java.home"), "bin", "java").toString();  // (any program that has --version)
        String qilin = System.getProperty("qilin"), disc = System.getProperty("disc");
        Device device = new Device(Files.createDirectories(root.resolve("files")).toFile(), root.resolve("recompile"), root.resolve("shared")) {
            @Override String appId() { return "pc"; }
            @Override List<String> clang() { return zig; }
            @Override List<String> qilin() { return List.of(qilin != null ? qilin : java); }
            @Override InputStream openKit() throws IOException { return Files.newInputStream(Path.of(arguments[0])); }
            @Override long freeMemory() { return Long.getLong("memory", 2L << 30); }
            @Override void linked(Game game, Path library) throws IOException {
                Files.copy(library, libs.resolve(game.key + ".so"), StandardCopyOption.REPLACE_EXISTING);
            }
        };
        DeviceBuild.selfTest(device, System.out::println);
        if (disc == null) return;
        // Its default.xbe, with the names alone of what is beside it: the build reads nothing else.
        Game game = DeviceBuild.importDisc(device, (staged, probe) -> {
            Files.createDirectory(staged.toPath());
            for (File file : new File(disc).listFiles()) {
                Path target = staged.toPath().resolve(file.getName());
                if (file.isDirectory()) Files.createDirectory(target);
                else if (file.getName().equalsIgnoreCase("default.xbe")) Files.copy(file.toPath(), target);
                else Files.writeString(target, "-");
            }
        }, System.out::println);
        long began = System.nanoTime();
        DeviceBuild.build(device, game, System.out::println);
        System.out.println(game + ": built in " + (System.nanoTime() - began) / 1_000_000_000L + " s");
        Files.copy(DeviceBuild.library(device, game).toPath(), libs.resolve("built-" + game.key + ".so"), StandardCopyOption.REPLACE_EXISTING);
    }
}
