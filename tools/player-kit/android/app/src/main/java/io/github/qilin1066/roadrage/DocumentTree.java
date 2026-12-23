package io.github.qilin1066.roadrage;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.function.LongConsumer;

final class DocumentTree {
    static final class Entry {
        final String id, name;
        final boolean folder;
        final long size;  // as the provider says, or -1 when it doesn't

        Entry(String id, String name, boolean folder, long size) {
            this.id = id;
            this.name = name;
            this.folder = folder;
            this.size = size;
        }
    }

    private DocumentTree() {}

    static List<Entry> children(ContentResolver resolver, Uri tree, String parent, boolean ignoreHidden) throws IOException {
        List<Entry> entries = new ArrayList<>();
        Set<String> names = new HashSet<>();
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE };
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("Cannot read the chosen folder.");
            while (cursor.moveToNext()) {
                String id = cursor.getString(0), name = cursor.getString(1), mime = cursor.getString(2);
                if (ignoreHidden && name != null && name.startsWith(".") && !name.equals(".") && !name.equals("..")) continue;
                if (id == null || id.isEmpty() || mime == null || mime.isEmpty() || name == null || name.isEmpty() ||
                    name.equals(".") || name.equals("..") || name.contains("/") || name.contains("\\"))
                    throw new IOException("The chosen folder contains an invalid file or directory entry.");
                // (This device's storage doesn't tell capitals apart: "Art" and "art" would be one folder.)
                if (!names.add(name.toLowerCase(java.util.Locale.ROOT)))
                    throw new IOException("The chosen folder contains two entries named " + name + " (in capitals or not), which this device can't keep apart.");
                long size = cursor.isNull(3) ? -1 : cursor.getLong(3);
                entries.add(new Entry(id, name, Document.MIME_TYPE_DIR.equals(mime), size));
            }
        }
        return entries;
    }

    private static boolean hasExecutable(List<Entry> entries) {
        for (Entry entry : entries)
            if (!entry.folder && entry.name.equalsIgnoreCase("default.xbe")) return true;
        return false;
    }

    // The extracted disc in the chosen folder, before anything is copied: the folder itself or the one folder in it
    // that holds default.xbe. (Any folder, all the downloads say, was copied whole and only then refused.)
    static String discFolder(ContentResolver resolver, Uri tree, String chosen) throws IOException {
        List<Entry> entries = children(resolver, tree, chosen, true);
        if (hasExecutable(entries)) return chosen;
        String found = null;
        for (Entry entry : entries) {
            if (!entry.folder) continue;
            boolean disc;
            try {
                disc = hasExecutable(children(resolver, tree, entry.id, true));
            } catch (IOException | RuntimeException e) {
                continue;  // one this app can't list isn't the disc
            }
            if (disc && found != null)
                throw new IOException("Several folders in this one hold a default.xbe. Choose the one that is this game's disc.");
            if (disc) found = entry.id;
        }
        if (found == null)
            throw new IOException("There's no default.xbe in this folder. Choose the folder your Xbox disc was extracted to, "
                + "or use \"Choose disc image\" for an .iso file.");
        return found;
    }

    private static void stopIfAsked() throws InterruptedIOException {
        if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("Stopped.");
    }

    // A chosen file's size, 0 where its provider doesn't say.
    static long size(ContentResolver resolver, Uri document) {
        try (Cursor cursor = resolver.query(document, new String[] { OpenableColumns.SIZE }, null, null, null)) {
            return cursor != null && cursor.moveToFirst() && !cursor.isNull(0) ? Math.max(0, cursor.getLong(0)) : 0;
        } catch (RuntimeException e) {
            return 0;
        }
    }

    // A chosen file's own name, as Android's shared storage takes it: a split image's parts are known by theirs.
    static String fileName(ContentResolver resolver, Uri document) {
        String name = null;
        try (Cursor cursor = resolver.query(document, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) name = cursor.getString(0);
        } catch (RuntimeException e) {
            name = null;
        }
        if (name == null) return "disc.iso";
        name = name.replaceAll("[\\p{Cntrl}\"*/:<>?\\\\|]", "_");
        if (name.length() > 80) name = name.substring(name.length() - 80);  // the end has the part's number
        return name.isEmpty() || name.startsWith(".") ? "disc" + name : name;
    }

    // The bytes the files under a chosen folder take, as the provider says (those it gives no size for left out).
    static long treeSize(ContentResolver resolver, Uri tree, String parent, boolean ignoreHidden) throws IOException {
        return treeSize(resolver, tree, parent, ignoreHidden, new HashSet<>());
    }

    private static long treeSize(ContentResolver resolver, Uri tree, String parent, boolean ignoreHidden, Set<String> ancestors) throws IOException {
        if (!ancestors.add(parent)) throw new IOException("The chosen folder contains a directory loop.");
        long total = 0;
        try {
            for (Entry entry : children(resolver, tree, parent, ignoreHidden))
                total += entry.folder ? treeSize(resolver, tree, entry.id, ignoreHidden, ancestors) : Math.max(entry.size, 0);
        } finally {
            ancestors.remove(parent);
        }
        return total;
    }

    // Room for `bytes` more in `folder`, else the reason (before gigabytes are copied and the device found full).
    static void checkRoom(File folder, long bytes) throws IOException {
        File existing = folder;
        while (existing != null && !existing.exists()) existing = existing.getParentFile();
        if (existing == null || bytes <= 0) return;
        long free = existing.getUsableSpace(), margin = 64L << 20;
        if (free > 0 && free < bytes + margin)
            throw new IOException("There isn't enough free space on this device: this needs " + ((bytes + margin) >> 20)
                + " MB and " + (free >> 20) + " MB are free. Free some, then try again.");
    }

    static void copyFile(ContentResolver resolver, Uri document, File target, long interval, LongConsumer progress) throws IOException {
        byte[] buffer = new byte[1024 * 1024];
        long copied = 0, expected = size(resolver, document);
        try (InputStream input = resolver.openInputStream(document)) {
            if (input == null) throw new IOException("Cannot open the chosen file.");
            try (OutputStream stream = Files.newOutputStream(target.toPath(), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
                for (int size; (size = input.read(buffer)) != -1;) {
                    stopIfAsked();
                    stream.write(buffer, 0, size);
                    long before = copied / interval;
                    copied += size;
                    if (copied / interval != before) progress.accept(copied);
                }
            }
        }
        if (expected > 0 && copied != expected)
            throw new IOException("The disc image came through cut short (" + (copied >> 20) + " of " + (expected >> 20)
                + " MB). Check it is fully downloaded to this device, then try again.");
    }

    static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                     long interval, LongConsumer progress) throws IOException {
        return copy(resolver, tree, parent, target, copied, ignoreHidden, interval, progress, new HashSet<>(), new byte[1024 * 1024]);
    }

    private static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                             long interval, LongConsumer progress, Set<String> ancestors, byte[] buffer) throws IOException {
        if (!ancestors.add(parent)) throw new IOException("The chosen folder contains a directory loop.");
        try {
            Files.createDirectory(target.toPath());
            for (Entry entry : children(resolver, tree, parent, ignoreHidden)) {
                File output = new File(target, entry.name);
                if (entry.folder) {
                    copied = copy(resolver, tree, entry.id, output, copied, ignoreHidden, interval, progress, ancestors, buffer);
                    continue;
                }
                Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, entry.id);
                long start = copied;
                try (InputStream input = resolver.openInputStream(document)) {
                    if (input == null) throw new IOException("Cannot open " + entry.name + ".");
                    try (OutputStream stream = Files.newOutputStream(output.toPath(), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
                        for (int size; (size = input.read(buffer)) != -1;) {
                            stopIfAsked();
                            stream.write(buffer, 0, size);
                            long before = copied / interval;
                            copied += size;
                            if (copied / interval != before) progress.accept(copied);
                        }
                    }
                }
                // A cloud folder's provider can end a file's stream early (the download dropped): the copy was kept short,
                // and the game then stopped on a damaged archive with no word of why.
                if (entry.size >= 0 && copied - start != entry.size)
                    throw new IOException(entry.name + " came through cut short (" + (copied - start) + " of " + entry.size
                        + " bytes). Check it is fully downloaded to this device, then try again.");
            }
            return copied;
        } finally {
            ancestors.remove(parent);
        }
    }
}
