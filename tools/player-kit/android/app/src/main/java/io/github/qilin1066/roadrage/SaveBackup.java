package io.github.qilin1066.roadrage;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.UncheckedIOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.stream.Collectors;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

// The games' saves to and from a zip the player keeps: the runtime's data folders are inside the app, where no file
// manager reaches them, so a new phone or an uninstall lost them. The zip holds each game's partition1 in a folder
// named as the game's data folder, as the desktops' qilin folder does, so saves can be moved between a PC and a
// phone. One with a bare partition1 (this app's own backups when it had only Road Rage, or one folder of a PC's
// zipped) is told apart by the title IDs the console keeps saves under.
final class SaveBackup {
    private static final String SAVES = "partition1", KEPT = "partition1.before-restore", STAGED = "partition1.restoring";
    private static final long LIMIT = 1L << 30;  // far above any saves: a wrong or broken zip can't fill the device

    private SaveBackup() {}

    // Each game's data folder; `files` is the app's own.
    static File data(File files, String saves) { return new File(files, "qilin/" + saves); }

    // The data folders' names, each once: Hit & Run's two releases share theirs.
    static Set<String> folders() {
        return Game.ALL.stream().map(game -> game.saves).collect(Collectors.toCollection(LinkedHashSet::new));
    }

    // A data folder's game for the player: Hit & Run without its release, as both use the saves.
    static String title(String saves) {
        for (Game game : Game.ALL)
            if (game.saves.equals(saves)) return game.title.replaceFirst(" \\([^)]*\\)$", "");
        return saves;
    }

    static List<String> saved(File files) {
        return folders().stream().filter(saves -> exists(data(files, saves))).collect(Collectors.toList());
    }

    // What a game has under partition1 (`name` within it) from its first start, saved or not: the title's name and
    // pictures, UDATA/<title ID>/TitleMeta.xbx, TitleImage.xbx and SaveImage.xbx. A save is in a folder of its own there.
    static boolean beforeAnySave(String name) {
        return name.toLowerCase(Locale.ROOT).matches("udata/[0-9a-f]{8}/(titlemeta|titleimage|saveimage)\\.xbx");
    }

    // Whether a game has saved anything. (One only started was backed up as if it had, and that put back replaced saves
    // with none.)
    static boolean exists(File data) {
        Path saves = new File(data, SAVES).toPath();
        if (!Files.isDirectory(saves)) return false;
        try (Stream<Path> entries = Files.walk(saves)) {
            return entries.anyMatch(file -> Files.isRegularFile(file)
                && !beforeAnySave(saves.relativize(file).toString().replace('\\', '/')));
        } catch (IOException | UncheckedIOException e) {
            return true;  // (the backup itself says what can't be read)
        }
    }

    static void write(File files, OutputStream out) throws IOException {
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (String saves : saved(files)) {
                Path root = new File(data(files, saves), SAVES).toPath();
                List<Path> all;
                try (Stream<Path> entries = Files.walk(root)) {
                    all = entries.sorted().collect(Collectors.toList());
                }
                for (Path file : all) {
                    if (file.equals(root)) continue;
                    boolean folder = Files.isDirectory(file);
                    String name = saves + "/" + SAVES + "/" + root.relativize(file).toString().replace('\\', '/');
                    zip.putNextEntry(new ZipEntry(folder ? name + "/" : name));
                    if (!folder) Files.copy(file, zip);
                    zip.closeEntry();
                }
            }
        }
    }

    // An entry's path under partition1, wherever that is in the zip ("" for none): a PC's whole data folder zipped
    // has the saves' older copies too (save-history/partition1), which aren't the saves.
    static String underSaves(String name) {
        String path = "/" + name.replace('\\', '/');
        int at = path.indexOf("/" + SAVES + "/");
        if (at < 0 || path.substring(0, at + 1).contains("/save-history/")) return "";
        return path.substring(at + SAVES.length() + 2);
    }

    // Whose saves an entry is part of: a data folder's name, "" where the zip doesn't say.
    static String owner(String name) {
        String path = name.replace('\\', '/'), under = underSaves(name);
        String above = path.substring(0, Math.max(0, path.length() - under.length() - SAVES.length() - 2));
        String folder = above.substring(above.lastIndexOf('/') + 1).toLowerCase(Locale.ROOT);
        for (Game game : Game.ALL)
            if (folder.equals(game.saves) || folder.equals(game.key)) return game.saves;
        String[] parts = under.split("/");
        for (Game game : Game.ALL)
            if (parts.length > 1 && parts[1].equalsIgnoreCase(game.titleId)) return game.saves;
        return "";
    }

    interface EntryUse {
        void use(String owner, String name, InputStream contents) throws IOException;
    }

    private static void files(InputStream in, EntryUse use) throws IOException {
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(in))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                String name = underSaves(entry.getName());
                if (!name.isEmpty() && !entry.isDirectory() && !name.endsWith("/")) use.use(owner(entry.getName()), name, zip);
            }
        } catch (ZipException | EOFException | IllegalArgumentException e) {  // (the last: a name in no encoding it knows)
            throw new IOException("This zip is damaged, or wasn't copied whole. Copy it to this device again, then choose it. ("
                + e.getMessage() + ")", e);
        }
    }

    // The games a zip has saves of ("" among them: some it doesn't say the game of), before anything is restored.
    static Set<String> contents(InputStream in) throws IOException {
        Set<String> found = new LinkedHashSet<>();
        files(in, (owner, name, contents) -> { if (!beforeAnySave(name)) found.add(owner); });
        if (found.isEmpty())
            throw new IOException("There are no saves in this file. Choose a zip made with \"Back up saves\", or one holding the partition1 folder.");
        return found;
    }

    // The saves of the games in `wanted` (contents()'s names, each with the data folder it goes to), everything
    // unpacked before any present save is touched; those are kept as partition1.before-restore.
    static void restore(File files, InputStream in, Map<String, String> wanted) throws IOException {
        Set<String> targets = new LinkedHashSet<>(wanted.values());
        for (String saves : targets) {
            File data = data(files, saves);
            recover(data);
            Files.createDirectories(new File(data, STAGED).toPath());
        }
        try {
            Set<String> unpacked = new LinkedHashSet<>();
            long[] total = { 0 };
            byte[] buffer = new byte[1 << 16];
            files(in, (owner, name, contents) -> {
                if (!wanted.containsKey(owner)) return;
                Path staged = data(files, wanted.get(owner)).toPath().resolve(STAGED);
                Path output = staged.resolve(name).normalize();
                if (!output.startsWith(staged) || output.equals(staged)) throw new IOException("The zip holds an invalid path.");
                Files.createDirectories(output.getParent());
                try (OutputStream file = Files.newOutputStream(output)) {
                    for (int size; (size = contents.read(buffer)) != -1;) {
                        total[0] += size;
                        if (total[0] > LIMIT) throw new IOException("The zip is too large to be these games' saves.");
                        file.write(buffer, 0, size);
                    }
                }
                unpacked.add(wanted.get(owner));
            });
            if (!unpacked.equals(targets)) throw new IOException("The file changed while it was read. Choose it again.");
            for (String target : targets) {
                Path folder = data(files, target).toPath(), saves = folder.resolve(SAVES), kept = folder.resolve(KEPT);
                DeviceBuild.remove(kept.toFile());
                if (Files.exists(saves)) Files.move(saves, kept, StandardCopyOption.ATOMIC_MOVE);
                Files.move(folder.resolve(STAGED), saves, StandardCopyOption.ATOMIC_MOVE);
            }
        } finally {
            for (String saves : targets) recover(data(files, saves));
        }
    }

    // A restore that stopped: its unpacked files, or the saves set aside and nothing in their place yet.
    static boolean interrupted(File data) {
        return new File(data, STAGED).exists() || (new File(data, KEPT).exists() && !new File(data, SAVES).exists());
    }

    static void recover(File data) throws IOException {
        File saves = new File(data, SAVES), kept = new File(data, KEPT);
        if (kept.exists() && !saves.exists()) Files.move(kept.toPath(), saves.toPath(), StandardCopyOption.ATOMIC_MOVE);
        DeviceBuild.remove(new File(data, STAGED));
    }
}
