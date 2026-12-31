package io.github.qilin1066.roadrage;

import android.content.ContentResolver;
import android.content.res.AssetFileDescriptor;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.SystemClock;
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

    private static final long LISTING = 60_000;  // how long a folder may take to be listed, in milliseconds

    private DocumentTree() {}

    static List<Entry> children(ContentResolver resolver, Uri tree, String parent, boolean ignoreHidden) throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE };
        // A folder kept online may be given in part, with a mark that the rest is still being fetched: taken as it was,
        // the disc was copied without those files, or had "no default.xbe".
        for (long end = SystemClock.elapsedRealtime() + LISTING;;) {
            try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
                if (cursor == null) throw new IOException(LostSource.TEXT);
                Bundle about = cursor.getExtras();
                String error = about == null ? null : about.getString(DocumentsContract.EXTRA_ERROR);
                if (error != null) throw new IOException("The chosen folder can't be read whole: " + error);
                if (about == null || !about.getBoolean(DocumentsContract.EXTRA_LOADING)) return entries(cursor, ignoreHidden);
            }
            if (SystemClock.elapsedRealtime() > end)
                throw new IOException("The app this folder is in is still fetching its list of files. Check your connection, or copy the folder to this device first, then try again.");
            try {
                Thread.sleep(500);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new InterruptedIOException("Stopped.");
            }
        }
    }

    // By the columns' names: some apps give their own columns in their own order, whatever is asked for.
    private static List<Entry> entries(Cursor cursor, boolean ignoreHidden) throws IOException {
        List<Entry> entries = new ArrayList<>();
        Set<String> names = new HashSet<>();
        int idAt = cursor.getColumnIndex(Document.COLUMN_DOCUMENT_ID), nameAt = cursor.getColumnIndex(Document.COLUMN_DISPLAY_NAME),
            mimeAt = cursor.getColumnIndex(Document.COLUMN_MIME_TYPE), sizeAt = cursor.getColumnIndex(Document.COLUMN_SIZE);
        if (idAt < 0 || nameAt < 0 || mimeAt < 0) throw new IOException("The app this folder is in doesn't list its files. Copy the folder to this device first, then choose it there.");
        while (cursor.moveToNext()) {
            String id = cursor.getString(idAt), name = cursor.getString(nameAt), mime = cursor.getString(mimeAt);
            if (ignoreHidden && name != null && name.startsWith(".") && !name.equals(".") && !name.equals("..")) continue;
            if (id == null || id.isEmpty() || mime == null || mime.isEmpty() || name == null || name.isEmpty() ||
                name.equals(".") || name.equals("..") || name.contains("/") || name.contains("\\"))
                throw new IOException("The chosen folder contains an invalid file or directory entry.");
            // (This device's storage doesn't tell capitals apart: "Art" and "art" would be one folder.)
            if (!names.add(name.toLowerCase(java.util.Locale.ROOT)))
                throw new IOException("The chosen folder contains two entries named " + name + " (in capitals or not), which this device can't keep apart.");
            long size = sizeAt < 0 || cursor.isNull(sizeAt) ? -1 : cursor.getLong(sizeAt);
            entries.add(new Entry(id, name, Document.MIME_TYPE_DIR.equals(mime), size));
        }
        return entries;
    }

    // The disc's program among its files (DiscImage.PROGRAMS); null: none.
    static Entry executable(List<Entry> entries) {
        for (String program : DiscImage.PROGRAMS)
            for (Entry entry : entries)
                if (!entry.folder && entry.name.equalsIgnoreCase(program)) return entry;
        return null;
    }

    private static boolean hasExecutable(List<Entry> entries) { return executable(entries) != null; }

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
                throw new IOException("Several folders in this one hold a default.xbe. Choose one of them: games are added one at a time.");
            if (disc) found = entry.id;
        }
        if (found == null)
            throw new IOException("There's no default.xbe in this folder. Choose the folder your Xbox disc was extracted to, "
                + "or use \"Add a game from a disc image\" for an .iso file.");
        return found;
    }

    private static void stopIfAsked() throws InterruptedIOException {
        if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("Stopped.");
    }

    // A chosen file's size, 0 where its provider doesn't say.
    static long size(ContentResolver resolver, Uri document) {
        try (Cursor cursor = resolver.query(document, new String[] { OpenableColumns.SIZE }, null, null, null)) {
            int at = cursor == null ? -1 : cursor.getColumnIndex(OpenableColumns.SIZE);
            return at >= 0 && cursor.moveToFirst() && !cursor.isNull(at) ? Math.max(0, cursor.getLong(at)) : 0;
        } catch (RuntimeException e) {
            return 0;
        }
    }

    // A folder's files, all together.
    static long size(ContentResolver resolver, Uri tree, String folder) throws IOException {
        return size(resolver, tree, folder, new HashSet<>());
    }

    private static long size(ContentResolver resolver, Uri tree, String folder, Set<String> seen) throws IOException {
        if (!seen.add(folder)) throw new IOException("The chosen folder contains a directory loop.");
        stopIfAsked();
        long all = 0;
        for (Entry entry : children(resolver, tree, folder, true))
            all += entry.folder ? size(resolver, tree, entry.id, seen) : Math.max(entry.size, 0);
        return all;
    }

    // A chosen file's own name, as Android's shared storage takes it: a split image's parts are known by theirs.
    static String fileName(ContentResolver resolver, Uri document) {
        String name = null;
        try (Cursor cursor = resolver.query(document, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            int at = cursor == null ? -1 : cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
            if (at >= 0 && cursor.moveToFirst()) name = cursor.getString(at);
        } catch (RuntimeException e) {
            name = null;
        }
        if (name == null) return "disc.iso";
        name = name.replaceAll("[\\p{Cntrl}\"*/:<>?\\\\|]", "_");
        if (name.length() > 80) name = name.substring(name.length() - 80);  // the end has the part's number
        return name.isEmpty() || name.startsWith(".") ? "disc" + name : name;
    }

    // `stop` reaches the app the file is in, which may be fetching the whole of it before it answers.
    private static InputStream open(ContentResolver resolver, Uri document, String name, CancellationSignal stop) throws IOException {
        AssetFileDescriptor file = resolver.openAssetFileDescriptor(document, "r", stop);
        if (file == null) throw new IOException("Cannot open " + name + ".");
        return file.createInputStream();
    }

    static void copyFile(ContentResolver resolver, Uri document, File target, long interval, CancellationSignal stop, LongConsumer progress) throws IOException {
        byte[] buffer = new byte[1024 * 1024];
        long copied = 0, expected = size(resolver, document);
        try (InputStream input = open(resolver, document, "the chosen file", stop)) {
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
            throw new IOException("The chosen file came through cut short (" + (copied >> 20) + " of " + (expected >> 20)
                + " MB). Check it is fully downloaded to this device, then try again.");
    }

    static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                     long interval, CancellationSignal stop, LongConsumer progress) throws IOException {
        return copy(resolver, tree, parent, target, copied, ignoreHidden, interval, stop, progress, new HashSet<>(), new byte[1024 * 1024]);
    }

    private static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                             long interval, CancellationSignal stop, LongConsumer progress, Set<String> ancestors, byte[] buffer) throws IOException {
        if (!ancestors.add(parent)) throw new IOException("The chosen folder contains a directory loop.");
        try {
            Files.createDirectory(target.toPath());
            for (Entry entry : children(resolver, tree, parent, ignoreHidden)) {
                File output = new File(target, entry.name);
                if (entry.folder) {
                    copied = copy(resolver, tree, entry.id, output, copied, ignoreHidden, interval, stop, progress, ancestors, buffer);
                    continue;
                }
                Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, entry.id);
                long start = copied;
                try (InputStream input = open(resolver, document, entry.name, stop)) {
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
                // (A size of 0 with bytes behind it is a provider that doesn't know it, as in copyFile.)
                if (entry.size > 0 && copied - start != entry.size)
                    throw new IOException(entry.name + " came through cut short (" + (copied - start) + " of " + entry.size
                        + " bytes). Check it is fully downloaded to this device, then try again.");
            }
            return copied;
        } finally {
            ancestors.remove(parent);
        }
    }
}
