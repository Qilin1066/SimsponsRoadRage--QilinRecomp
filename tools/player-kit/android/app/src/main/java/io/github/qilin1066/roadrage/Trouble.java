package io.github.qilin1066.roadrage;

import java.io.File;
import java.io.IOException;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileSystemException;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.regex.Pattern;

// What a failed copy or build is told as.
final class Trouble {
    private Trouble() {}

    // For the player: a full device said as that, and what is only a file's path (Java's own errors) as a sentence.
    static String reason(Throwable e) {
        for (Throwable t = e; t != null; t = t.getCause()) {
            String text = String.valueOf(t.getMessage());
            if (text.contains("ENOSPC") || text.contains("No space left") || text.contains("EDQUOT") || text.contains("quota exceeded"))
                return "There isn't enough free space on this device. Free some, then try again.";
        }
        if (LostSource.is(e)) return LostSource.TEXT;
        String text = e.getMessage();
        if (e instanceof FileSystemException)
            return "The app can't read or write one of its files (" + e.getClass().getSimpleName() + ": " + text + "). Restart the device, then try again.";
        return text == null || text.isEmpty() ? e.toString() : text;
    }

    // Where the player keeps the disc, in Android's words for a chosen file (its folders and name, often their own): the
    // log goes to others. The app's own folders say nothing of them.
    private static final Pattern PLACE = Pattern.compile("(content://[^/\\s]+/|file://"
        + "|/(?:storage|sdcard|mnt)/(?!\\S*/Android/data/)|\\b(?:primary|home|raw|[0-9A-F]{4}-[0-9A-F]{4})(?::|%3A)(?=\\S))[^\\r\\n]*");
    static String withoutPlaces(String text) { return PLACE.matcher(text).replaceAll("$1…"); }

    // Into the log a report brings along: a disc that couldn't be added left only its first line there, and the reason
    // was gone with the message.
    static void note(File log, String what, Throwable e) {
        StringWriter all = new StringWriter();
        e.printStackTrace(new PrintWriter(all, true));
        try {
            Files.write(log.toPath(), ("\n" + withoutPlaces(what + ": " + reason(e) + "\n" + all)).getBytes(StandardCharsets.UTF_8),
                StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        } catch (IOException | RuntimeException full) {
            // (No room for that either: the message is on the screen.)
        }
    }
}
