package io.github.qilin1066.roadrage;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

// The Android app's save backup, on a PC with no Android: java -cp <classes>:android.jar ...SaveBackupTest <empty folder>
// (.github/workflows/android-java.yml).
final class SaveBackupTest {
    private static void same(String what, Object got, Object want) {
        if (!got.equals(want)) throw new AssertionError(what + ": got [" + got + "], want [" + want + "]");
    }

    public static void main(String[] arguments) throws Exception {
        same("a backup's entry", SaveBackup.underSaves("partition1/UDATA/x"), "UDATA/x");
        same("a PC's data folder", SaveBackup.underSaves("qilin\\roadrage\\partition1\\UDATA\\x"), "UDATA/x");
        same("an older copy of a save", SaveBackup.underSaves("roadrage/save-history/partition1/x/1.bin"), "");
        same("another file", SaveBackup.underSaves("notes.txt"), "");

        File data = new File(arguments[0], "roadrage");
        Path saves = data.toPath().resolve("partition1"), kept = data.toPath().resolve("partition1.before-restore");
        Path folder = saves.resolve("UDATA/45410013"), save = folder.resolve("A.SAV");
        Files.createDirectories(folder);
        Files.writeString(save, "backed up");
        ByteArrayOutputStream zip = new ByteArrayOutputStream();
        SaveBackup.write(data, zip);
        Files.writeString(save, "since");
        SaveBackup.restore(data, new ByteArrayInputStream(zip.toByteArray()));
        same("the save restored", Files.readString(save), "backed up");
        same("the one before kept", Files.readString(kept.resolve("UDATA/45410013/A.SAV")), "since");
        same("nothing left over", SaveBackup.interrupted(data), false);

        String refused = "";
        try {
            SaveBackup.restore(data, new ByteArrayInputStream("not a zip".getBytes()));
        } catch (IOException e) {
            refused = e.getMessage();
        }
        same("another file refused", refused.startsWith("There are no saves in this file."), true);
        same("the save untouched", Files.readString(save), "backed up");

        // The app ended with the saves set aside and the new ones not in place yet.
        Files.move(saves, data.toPath().resolve("partition1.restoring"));
        same("noticed", SaveBackup.interrupted(data), true);
        SaveBackup.recover(data);
        same("the saves put back", Files.readString(save), "since");
        same("recovered", SaveBackup.interrupted(data), false);
        System.out.println("SaveBackup: ok");
    }
}
