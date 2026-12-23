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
        for (Game game : Game.ALL) {
            SaveBackupTest.same(game + " in games.sh", kit.contains("'" + game.title + "'") || kit.contains("\"" + game.title + "\""), true);
            String memory = game == Game.ROAD_RAGE ? "compile_memory_mb=800\\n" : "compile_memory_mb=1200\\n";
            SaveBackupTest.same(game + "'s memory", kit.contains(memory) && memory.contains("=" + game.compileMemoryMb + "\\n"), true);
        }
        Identity disc = new Identity("{\"ok\": true, \"game\": \"scarface\", \"title\": \"x\", \"message\": \"a \\\"game\\\": \\\"b\\\" \\u00e9\"}");
        SaveBackupTest.same("identify's game", disc.game.key, "scarface");
        SaveBackupTest.same("identify's message", disc.message, "a \"game\": \"b\" \u00e9");
        SaveBackupTest.same("no answer", new Identity("{").message, "");
        System.out.println("Game: ok");
    }
}
