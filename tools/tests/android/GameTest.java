package io.github.qilin1066.roadrage;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// The Android app's list of games against the recompiler's and the desktop downloads': GameTest <repository>
// (tools/tests/android/run.sh).
final class GameTest {
    public static void main(String[] arguments) throws Exception {
        Path root = Path.of(arguments[0]);
        String builds = Files.readString(root.resolve("recomp/src/game_builds.hpp"));
        Matcher build = Pattern.compile("SupportedBuild k\\w+\\{\\s*\"([^\"]+)\", \"[^\"]+\", \"[^\"]+\", 0x(\\w+)u, \\d+u,\\s*\"([^\"]+)\"").matcher(builds);
        Set<String> theirs = new TreeSet<>(), ours = new TreeSet<>();
        while (build.find()) theirs.add(build.group(3) + "|" + build.group(1) + "|" + build.group(2).toUpperCase());
        for (Game game : Game.ALL) ours.add(game.key + "|" + game.title + "|" + game.titleId);
        SaveBackupTest.same("the recompiler's games", ours, theirs);

        String kit = Files.readString(root.resolve("tools/player-kit/games.sh"));
        for (Game game : Game.ALL)
            SaveBackupTest.same(game + " in games.sh", kit.contains("'" + game.title + "'") || kit.contains("\"" + game.title + "\""), true);
        Identity disc = new Identity("{\"ok\": true, \"game\": \"scarface\", \"title\": \"x\", \"message\": \"a \\\"game\\\": \\\"b\\\" \\u00e9\"}");
        SaveBackupTest.same("identify's game", disc.game.key, "scarface");
        SaveBackupTest.same("identify's message", disc.message, "a \"game\": \"b\" \u00e9");
        SaveBackupTest.same("no answer", new Identity("{").message, "");

        SaveBackupTest.same("Vulkan 1.3", VulkanSupport.enough(0x00403000), true);
        SaveBackupTest.same("Vulkan 1.1", VulkanSupport.enough(0x00401000), false);
        SaveBackupTest.same("Vulkan 1.1's answer", VulkanSupport.status(0x00401000), "This device has Vulkan 1.1. The game needs Vulkan 1.3.");
        SaveBackupTest.same("no Vulkan's answer", VulkanSupport.status(0), "This device has no Vulkan. The game needs Vulkan 1.3.");

        // How a run ended, as Android's ApplicationExitInfo numbers it (tools/player-kit/android's GameExit).
        final int foreground = 100, cached = 400;
        SaveBackupTest.same("left by the player", GameExit.text(2, 9, foreground), "");       // a signal: GameActivity's own
        SaveBackupTest.same("quit in its menu", GameExit.text(1, 0, foreground), "");
        SaveBackupTest.same("a stop of the runtime's", GameExit.text(1, 3, foreground).startsWith("The game stopped because of an error."), true);
        SaveBackupTest.same("a crash", GameExit.text(5, 11, foreground).startsWith("The game stopped because of an error."), true);
        SaveBackupTest.same("memory, while played", GameExit.text(3, 0, foreground).contains("short of memory"), true);
        SaveBackupTest.same("memory, in the background", GameExit.text(3, 0, cached), "");
        System.out.println("Game: ok");
    }
}
