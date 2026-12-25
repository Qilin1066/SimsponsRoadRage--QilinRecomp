package io.github.qilin1066.roadrage;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;
import java.util.stream.Collectors;
import java.util.stream.Stream;

// Stands in for the app's recompiler and compiler in DeviceBuildTest, a program of its own as they are. A disc's
// default.xbe is a line of text here: a game's key, or anything else for another disc.
final class FakeTools {
    private static String after(List<String> arguments, String option) { return arguments.get(arguments.indexOf(option) + 1); }

    public static void main(String[] all) throws IOException {
        List<String> arguments = Arrays.asList(all);
        // Ended as Android ends a program for memory, half its work written: as often as the file of that step says.
        Path left = Path.of(System.getProperty("qilin.ends", ""), all[0] + ".ends");
        int ends = Files.exists(left) ? Integer.parseInt(Files.readString(left)) : 0;
        if (ends > 0) {
            Files.writeString(left, String.valueOf(ends - 1));
            Files.writeString(all[0].equals("lift") ? Path.of(after(arguments, "--out"), "half.cpp") : Path.of(after(arguments, "-o")), "half");
            Runtime.getRuntime().halt(137);
        }
        switch (all[0]) {
        case "identify":
            Path folder = Path.of(all[1]);
            boolean whole = Files.isDirectory(folder.resolve("art"));
            String disc = "";
            if (Files.isDirectory(folder))
                try (Stream<Path> files = Files.list(folder)) {
                    for (Path file : files.collect(Collectors.toList()))
                        if (file.getFileName().toString().equalsIgnoreCase("default.xbe")) disc = Files.readString(file).trim();
                }
            boolean known = Game.find(disc) != null;
            System.out.print("{\"ok\": " + (known && whole) + ", \"game\": \"" + (known ? disc : "") + "\", \"message\": \""
                + (known ? "no art folder" : disc.isEmpty() ? "a zip archive: unpack it" : "This is " + disc + ", not a game that can be built here.") + "\"}\n");
            System.exit(known ? whole ? 0 : 2 : disc.isEmpty() ? 2 : 3);
            break;
        case "lift":
            if (Files.exists(Path.of(all[1], "bad"))) {
                System.err.println("qilin: error: it can't be lifted");
                System.exit(1);
            }
            for (String name : List.of("a.cpp", "b.cpp")) Files.writeString(Path.of(after(arguments, "--out"), name), name + " " + String.join(" ", all));
            break;
        case "clang":
            Files.writeString(Path.of(after(arguments, "-o")), "object");
            break;
        case "ld.lld":
            Files.writeString(Path.of(after(arguments, "-o")), String.join("\n", all));
            break;
        default:
            System.exit(9);
        }
    }
}
