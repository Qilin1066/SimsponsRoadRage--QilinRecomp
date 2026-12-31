package io.github.qilin1066.roadrage;

import java.io.File;
import java.nio.file.Path;
import java.util.List;

// The games this app builds, each release a game of its own: tools/player-kit/games.sh's and the recompiler's
// (recomp/src/game_builds.hpp), whose keys and titles these are (tools/tests/android/GameTest.java compares them).
final class Game {
    final String key;       // the recompiler's, and the name of the game's start-up in the kit (runners/<key>.a)
    final String title;
    final String titleId;   // the console keeps a game's saves under it
    final String saves;     // the data folder's name: Hit & Run's two releases are one game and share theirs
    // What compiling one file is given: with this compiler and these flags for ARM64, run on a PC, the largest files
    // of Road Rage took 269 MB, of Hit & Run 172 and of Dark Summit 145. Crash Tag Team Racing and Scarface aren't
    // measured, but are divided as Hit & Run and Dark Summit are, a file for each 16 KB of the game's code
    // (recomp/src/main.cpp, kShardBytes): even Hit & Run's four largest files made into one took only 211 MB. A
    // compile that does run out is run again alone. (games.sh's figures are higher: the desktops' compilers make
    // debug information.)
    final int compileMemoryMb;
    // What a build needs free while it runs, the generated code, its objects and the game: 190 MB
    // for 19,010 functions, and Scarface, the largest, has 24,288.
    final int buildSpaceMb;

    private Game(String key, String title, String titleId, String saves, int compileMemoryMb, int buildSpaceMb) {
        this.key = key;
        this.title = title;
        this.titleId = titleId;
        this.saves = saves;
        this.compileMemoryMb = compileMemoryMb;
        this.buildSpaceMb = buildSpaceMb;
    }

    static final Game ROAD_RAGE = new Game("roadrage", "The Simpsons: Road Rage (USA)", "45410013", "roadrage", 400, 250);
    static final List<Game> ALL = List.of(
        ROAD_RAGE,
        // (Its certificate has no title ID, so its saves are under eight zeros.)
        new Game("roadrage-e3", "The Simpsons: Road Rage (E3 2001 demo)", "00000000", "roadrage-e3", 400, 250),
        new Game("hit-and-run", "The Simpsons: Hit & Run (PAL)", "56550015", "hit-and-run", 400, 300),
        new Game("hit-and-run-usa", "The Simpsons: Hit & Run (USA, Japan)", "56550015", "hit-and-run", 400, 300),
        new Game("crash-tag-team-racing", "Crash Tag Team Racing (USA)", "56550041", "crash-tag-team-racing", 400, 400),
        new Game("dark-summit", "Dark Summit (USA)", "54510004", "dark-summit", 400, 250),
        new Game("scarface", "Scarface: The World Is Yours (USA, Europe)", "5655003F", "scarface", 400, 400));

    static Game find(String key) {
        for (Game game : ALL)
            if (game.key.equals(key)) return game;
        return null;
    }

    // Road Rage's places are the ones it had when the app built nothing else: an app updated from then finds the
    // game it imported, and its saves, where they are.
    private boolean first() { return this == ROAD_RAGE; }

    // The built game, which imported copy is in use, and what they were made from; `recompile` is the app's own
    // folder for that, which the compiler's kit and the build under way share.
    Path work(Path recompile) { return first() ? recompile : recompile.resolve("games").resolve(key); }

    // The imported disc (the first of its two places: DeviceBuild.discPath); `shared` holds all of them.
    Path disc(Path shared) { return first() ? shared.resolve("disc") : shared.resolve("games").resolve(key).resolve("disc"); }

    // The runtime's data folder: GameActivity's XDG_DATA_HOME, then run.cpp's runner_data_folder.
    File data(File files) { return new File(files, "qilin/" + saves); }
    File log(File files) { return new File(data(files), key + ".log"); }
    File previousLog(File files) { return new File(data(files), key + "-previous.log"); }

    // `qilin lift` takes a release other than Road Rage's only when told to (games.sh's step.1).
    List<String> liftOptions() { return first() ? List.of() : List.of("--any-build"); }

    @Override public String toString() { return title; }
}
