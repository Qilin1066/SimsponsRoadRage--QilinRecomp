package io.github.qilin1066.roadrage;

import java.io.File;
import java.io.IOException;
import java.nio.file.AccessDeniedException;
import java.nio.file.Files;
import java.nio.file.Path;

// What a failed copy or build says on the screen, and that the log a report brings along has it.
final class TroubleTest {
    private static void has(String text, String part) {
        if (!text.contains(part)) throw new AssertionError("no \"" + part + "\" in: " + text);
    }

    public static void main(String[] args) throws IOException {
        has(Trouble.reason(new IOException("The copy failed", new IOException("write failed: ENOSPC (No space left on device)"))), "enough free space");
        has(Trouble.reason(new IOException("There's no default.xbe in this folder.")), "There's no default.xbe in this folder.");
        // (Java's own error is the path alone.)
        has(Trouble.reason(new AccessDeniedException("/storage/emulated/0/disc.importing")), "The app can't read or write one of its files (AccessDeniedException: /storage/emulated/0/disc.importing). Restart");
        has(Trouble.reason(new NullPointerException()), "NullPointerException");

        File log = new File(args[0]);
        Files.writeString(log.toPath(), "Importing a game\n");
        Trouble.note(log, "Could not add the game", new IOException("There's no default.xbe in this folder."));
        String kept = Files.readString(Path.of(args[0]));
        has(kept, "Importing a game\n");
        has(kept, "Could not add the game: There's no default.xbe in this folder.");
        has(kept, "TroubleTest.main");
        // Not where the player keeps the disc, which the log is no place for; the app's own folder stays.
        String own = "/storage/emulated/0/Android/data/io.github.qilin1066.roadrage/files/disc.importing";
        Trouble.note(log, "Could not add the game", new IOException("Missing file for primary:Download/Ann Other/My disc.iso at /storage/emulated/0/Download/Ann Other/My disc.iso",
            new SecurityException("No access to content://com.android.externalstorage.documents/tree/1A2B-3C4D%3AAnn%20Other")));
        Trouble.note(log, "Could not add the game", new IOException("open failed: /storage/1A2B-3C4D/Ann Other/x.iso"));
        Trouble.note(log, "Could not add the game", new AccessDeniedException(own));
        kept = Files.readString(Path.of(args[0]));
        if (kept.contains("Ann") || kept.contains("My disc")) throw new AssertionError("the player's own folder is in the log: " + kept);
        has(kept, "Missing file for primary:…");
        has(kept, "content://com.android.externalstorage.documents/…");
        has(kept, own);
        Trouble.note(new File(log, "no such folder/log"), "Could not add the game", new IOException("Full"));  // no worse than the failure itself
        System.out.println("TroubleTest: passed");
    }
}
