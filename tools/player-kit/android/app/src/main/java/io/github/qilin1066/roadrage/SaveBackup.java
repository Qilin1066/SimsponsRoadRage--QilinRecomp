package io.github.qilin1066.roadrage;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.List;
import java.util.stream.Collectors;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

// The game's saves to and from a zip the player keeps: the runtime's data folder is inside the app, where no file
// manager reaches it, so a new phone or an uninstall lost them. The zip holds partition1 as the desktops' data
// folder does, so saves can be moved between a PC and a phone.
final class SaveBackup {
    private static final String SAVES = "partition1", KEPT = "partition1.before-restore", STAGED = "partition1.restoring";
    private static final long LIMIT = 1L << 30;  // far above any saves: a wrong or broken zip can't fill the device

    private SaveBackup() {}

    static boolean exists(File data) {
        File saves = new File(data, SAVES);
        String[] names = saves.list();
        return names != null && names.length > 0;
    }

    static void write(File data, OutputStream out) throws IOException {
        Path root = new File(data, SAVES).toPath();
        List<Path> files;
        try (Stream<Path> entries = Files.walk(root)) {
            files = entries.sorted().collect(Collectors.toList());
        }
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (Path file : files) {
                if (file.equals(root)) continue;
                String name = SAVES + "/" + root.relativize(file);
                if (Files.isDirectory(file)) {
                    zip.putNextEntry(new ZipEntry(name + "/"));
                } else {
                    zip.putNextEntry(new ZipEntry(name));
                    Files.copy(file, zip);
                }
                zip.closeEntry();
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

    // Everything unpacked before the present saves are touched; those are kept as partition1.before-restore.
    static void restore(File data, InputStream in) throws IOException {
        recover(data);
        Path folder = Files.createDirectories(data.toPath());
        Path staged = folder.resolve(STAGED), saves = folder.resolve(SAVES), kept = folder.resolve(KEPT);
        DeviceBuild.remove(staged.toFile());
        Files.createDirectory(staged);
        try {
            int files = 0;
            long total = 0;
            byte[] buffer = new byte[1 << 16];
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(in))) {
                for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                    String name = underSaves(entry.getName());
                    if (name.isEmpty()) continue;
                    Path output = staged.resolve(name).normalize();
                    if (!output.startsWith(staged) || output.equals(staged)) throw new IOException("The zip holds an invalid path.");
                    if (entry.isDirectory() || name.endsWith("/")) { Files.createDirectories(output); continue; }
                    Files.createDirectories(output.getParent());
                    try (OutputStream file = Files.newOutputStream(output)) {
                        for (int size; (size = zip.read(buffer)) != -1;) {
                            total += size;
                            if (total > LIMIT) throw new IOException("The zip is too large to be this game's saves.");
                            file.write(buffer, 0, size);
                        }
                    }
                    ++files;
                }
            }
            if (files == 0)
                throw new IOException("There are no saves in this file. Choose a zip made with \"Back up saves\", or one holding the partition1 folder.");
            DeviceBuild.remove(kept.toFile());
            if (Files.exists(saves)) Files.move(saves, kept, StandardCopyOption.ATOMIC_MOVE);
            Files.move(staged, saves, StandardCopyOption.ATOMIC_MOVE);
        } finally {
            recover(data);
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
