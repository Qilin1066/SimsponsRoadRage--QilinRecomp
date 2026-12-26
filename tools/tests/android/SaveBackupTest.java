package io.github.qilin1066.roadrage;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

// The Android app's save backup, on a PC with no Android: java -cp <classes>:android.jar ...SaveBackupTest <empty folder>
// (tools/tests/android/run.sh).
final class SaveBackupTest {
    static void same(String what, Object got, Object want) {
        if (!got.equals(want)) throw new AssertionError(what + ": got [" + got + "], want [" + want + "]");
    }

    private static InputStream zip(String... names) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (String name : names) {
                zip.putNextEntry(new ZipEntry(name));
                zip.write(name.getBytes());
                zip.closeEntry();
            }
        }
        return new ByteArrayInputStream(bytes.toByteArray());
    }

    private static Path save(File files, String game, String id) throws IOException {
        Path save = files.toPath().resolve("qilin/" + game + "/partition1/UDATA/" + id + "/A.SAV");
        Files.createDirectories(save.getParent());
        return save;
    }

    public static void main(String[] arguments) throws Exception {
        same("a backup's entry", SaveBackup.underSaves("partition1/UDATA/x"), "UDATA/x");
        same("a PC's data folder", SaveBackup.underSaves("qilin\\roadrage\\partition1\\UDATA\\x"), "UDATA/x");
        same("an older copy of a save", SaveBackup.underSaves("roadrage/save-history/partition1/x/1.bin"), "");
        same("another file", SaveBackup.underSaves("notes.txt"), "");

        // Whose saves: by the folder partition1 is in, else by the title ID in it.
        same("by folder", SaveBackup.owner("qilin/scarface/partition1/x"), "scarface");
        same("Hit & Run's other release", SaveBackup.owner("hit-and-run-usa/partition1/x"), "hit-and-run");
        same("by title ID", SaveBackup.owner("partition1/UDATA/5655003f/x"), "scarface");
        same("by title ID, in a folder renamed", SaveBackup.owner("my saves/partition1/TDATA/54510004/x"), "dark-summit");
        same("not said", SaveBackup.owner("partition1/x"), "");
        same("a title without its release", SaveBackup.title("hit-and-run"), "The Simpsons: Hit & Run");

        // Two games in one backup, restored together and one alone.
        File files = new File(arguments[0], "files");
        Path rage = save(files, "roadrage", "45410013"), hit = save(files, "hit-and-run", "56550015");
        Files.writeString(rage, "rage backed up");
        Files.writeString(hit, "hit backed up");
        same("the games with saves", SaveBackup.saved(files), List.of("roadrage", "hit-and-run"));
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        SaveBackup.write(files, out);
        byte[] backup = out.toByteArray();
        same("its games", SaveBackup.contents(new ByteArrayInputStream(backup)), Set.of("roadrage", "hit-and-run"));
        Files.writeString(rage, "rage since");
        Files.writeString(hit, "hit since");
        SaveBackup.restore(files, new ByteArrayInputStream(backup), Map.of("hit-and-run", "hit-and-run"));
        same("the one asked for restored", Files.readString(hit), "hit backed up");
        same("the other left alone", Files.readString(rage), "rage since");
        same("the one before kept", Files.readString(files.toPath().resolve("qilin/hit-and-run/partition1.before-restore/UDATA/56550015/A.SAV")),
            "hit since");
        SaveBackup.restore(files, new ByteArrayInputStream(backup), Map.of("hit-and-run", "hit-and-run", "roadrage", "roadrage"));
        same("both restored", Files.readString(rage) + ", " + Files.readString(hit), "rage backed up, hit backed up");

        // A backup made before the app had more than Road Rage: a bare partition1.
        same("an old backup's game", SaveBackup.contents(zip("partition1/UDATA/45410013/A.SAV")), Set.of("roadrage"));
        SaveBackup.restore(files, zip("partition1/UDATA/45410013/A.SAV"), Map.of("roadrage", "roadrage"));
        same("an old backup restored", Files.readString(rage), "partition1/UDATA/45410013/A.SAV");
        // One that doesn't say: to the game the player has chosen.
        SaveBackup.restore(files, zip("partition1/B.SAV"), Map.of("", "scarface"));
        same("one that doesn't say", Files.exists(files.toPath().resolve("qilin/scarface/partition1/B.SAV")), true);
        for (String saves : SaveBackup.folders()) same("nothing left over", SaveBackup.interrupted(SaveBackup.data(files, saves)), false);

        // A game that was only started has its title's files and no save: nothing to back up, or to put over real saves.
        File started = new File(arguments[0], "started");
        Path title = Files.createDirectories(started.toPath().resolve("qilin/scarface/partition1/UDATA/5655003F"));
        Files.createDirectories(started.toPath().resolve("qilin/scarface/partition1/TDATA/5655003F"));
        for (String name : List.of("SaveImage.xbx", "TitleImage.xbx", "TitleMeta.xbx")) Files.writeString(title.resolve(name), "x");
        same("only started", SaveBackup.saved(started), List.of());
        Files.writeString(Files.createDirectories(title.resolve("0001")).resolve("SaveMeta.xbx"), "x");
        same("saved", SaveBackup.saved(started), List.of("scarface"));

        Files.writeString(rage, "kept");
        String refused = "";
        try {
            SaveBackup.contents(new ByteArrayInputStream("not a zip".getBytes()));
        } catch (IOException e) {
            refused = e.getMessage();
        }
        same("another file refused", refused.startsWith("There are no saves in this file."), true);
        for (String[] bad : new String[][] {
                { "a backup with no save", "There are no saves in this file." }, { "a zip cut short", "This zip is damaged, or wasn't copied whole." },
                { "a zip cut off after a file", "This zip is damaged, or wasn't copied whole." } }) {
            byte[] bytes = bad[0].endsWith("a file") ? java.util.Arrays.copyOf(backup, new String(backup, java.nio.charset.StandardCharsets.ISO_8859_1).indexOf("PK\1\2"))
                : bad[0].startsWith("a zip") ? java.util.Arrays.copyOf(backup, new String(backup, java.nio.charset.StandardCharsets.ISO_8859_1).indexOf("A.SAV") + 8)
                : zip("roadrage/partition1/UDATA/45410013/TitleMeta.xbx").readAllBytes();
            refused = "";
            try {
                SaveBackup.contents(new ByteArrayInputStream(bytes));
            } catch (IOException e) {
                refused = e.getMessage();
            }
            same(bad[0] + " (" + refused + ")", refused.startsWith(bad[1]), true);
        }
        refused = "";
        try {
            SaveBackup.restore(files, zip("roadrage/partition1/../../../x"), Map.of("roadrage", "roadrage"));
        } catch (IOException e) {
            refused = e.getMessage();
        }
        same("a path outside refused", refused, "The zip holds an invalid path.");
        same("the save untouched", Files.readString(rage), "kept");

        // The app ended with the saves set aside and the new ones not in place yet.
        File data = SaveBackup.data(files, "roadrage");
        DeviceBuild.remove(new File(data, "partition1.before-restore"));
        Files.move(data.toPath().resolve("partition1"), data.toPath().resolve("partition1.before-restore"));
        Files.createDirectory(data.toPath().resolve("partition1.restoring"));
        same("noticed", SaveBackup.interrupted(data), true);
        SaveBackup.recover(data);
        same("the saves put back", Files.readString(rage), "kept");
        same("recovered", SaveBackup.interrupted(data), false);
        System.out.println("SaveBackup: ok");
    }
}
