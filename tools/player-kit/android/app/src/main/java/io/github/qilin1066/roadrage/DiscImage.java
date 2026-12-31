package io.github.qilin1066.roadrage;

import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.function.LongConsumer;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

// An Xbox disc image read where the player keeps it. The recompiler's own extractor (recomp/src/xiso.cpp, whose
// checks these follow) opens files by name, which an app can't do with a chosen one: the image had to be copied into
// the app first, so a disc of several gigabytes needed twice that, and which game it is was only known at the end.
final class DiscImage {
    // Not an Xbox disc at all, as far as can be read: the recompiler names what it is from its start.
    static final class NotXboxException extends IOException {
        private static final long serialVersionUID = 1;
        NotXboxException() { super("This isn't an Xbox disc image."); }
        NotXboxException(IOException said) { super(said.getMessage(), said); }
    }

    static final class Entry {
        final String path;
        final long offset, size;
        final boolean folder;

        Entry(String path, long offset, long size, boolean folder) {
            this.path = path;
            this.offset = offset;
            this.size = size;
            this.folder = folder;
        }
    }

    private static final int SECTOR = 2048, HEADER = 14;
    private static final byte[] MAGIC = "MICROSOFT*XBOX*MEDIA".getBytes(StandardCharsets.US_ASCII);
    // Where the game partition starts: an image of it alone, then dumps of the whole disc.
    private static final long[] PARTITIONS = { 0, 0x18300000L, 0x0FD90000L, 0x02080000L };
    private static final String DAMAGED = "The disc image is damaged. Copy or make it again.";

    final List<Entry> entries = new ArrayList<>();
    private final List<FileChannel> parts;
    private final long[] starts;  // each part's place in the whole image, then the image's size
    private long partition;

    DiscImage(List<FileChannel> parts) throws IOException {
        this.parts = parts;
        starts = new long[parts.size() + 1];
        for (int i = 0; i < parts.size(); ++i) starts[i + 1] = starts[i] + parts.get(i).size();
        ByteBuffer volume = volume();
        long root = u32(volume, 20), size = u32(volume, 24);
        if (size != 0) walk(root, size, "", 0, new HashSet<>());
    }

    private long size() { return starts[parts.size()]; }

    private ByteBuffer read(long at, int size) throws IOException {
        ByteBuffer out = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
        read(at, out);
        out.flip();
        return out;
    }

    // Fills `out` from the image's byte `at`, across its parts.
    private void read(long at, ByteBuffer out) throws IOException {
        int end = out.limit();
        for (int i = 0; i < parts.size() && out.position() < end; ++i) {
            if (at >= starts[i + 1]) continue;
            out.limit((int) Math.min(end, out.position() + (starts[i + 1] - at)));
            while (out.hasRemaining()) {
                int got = parts.get(i).read(out, at - starts[i]);
                if (got <= 0) throw new EOFException("The disc image could not be read to its end.");
                at += got;
            }
            out.limit(end);
        }
        if (out.position() < end) throw new EOFException("The disc image could not be read to its end.");
    }

    private static long u32(ByteBuffer from, int at) { return from.getInt(at) & 0xFFFFFFFFL; }
    private static int u16(ByteBuffer from, int at) { return from.getShort(at) & 0xFFFF; }

    private ByteBuffer volume() throws IOException {
        for (long start : PARTITIONS) {
            long at = start + 32 * SECTOR;
            if (at + SECTOR > size()) continue;
            ByteBuffer volume = read(at, SECTOR);
            if (!magic(volume, 0)) continue;
            if (!magic(volume, SECTOR - MAGIC.length)) throw new IOException(DAMAGED);
            partition = start;
            return volume;
        }
        throw new NotXboxException();
    }

    private static boolean magic(ByteBuffer from, int at) {
        return Arrays.equals(Arrays.copyOfRange(from.array(), at, at + MAGIC.length), MAGIC);
    }

    // Where something of the disc is, once it is known to be there.
    private long place(long sector, long size) throws IOException {
        long at = partition + sector * SECTOR;
        if (at + size > size())
            throw new IOException("The disc image is cut short: part of the disc isn't in it. If it is split in parts, choose all of them "
                + "together. Otherwise copy or make it again.");
        return at;
    }

    private void walk(long sector, long size, String prefix, int depth, Set<Long> open) throws IOException {
        long at = place(sector, size);
        if (depth > 64 || size > 64 << 20 || !open.add(at)) throw new IOException(DAMAGED);
        ByteBuffer table = read(at, (int) size);
        Set<Integer> seen = new HashSet<>();
        Set<String> names = new HashSet<>();
        List<Integer> waiting = new ArrayList<>();
        if (size >= 2 && u16(table, 0) != 0xFFFF) waiting.add(0);  // (an empty folder's table is padding)
        while (!waiting.isEmpty()) {
            int entry = waiting.remove(waiting.size() - 1);
            if (entry + HEADER > size || !seen.add(entry)) throw new IOException(DAMAGED);
            int length = table.get(entry + 13) & 0xFF;
            if (length == 0 || entry + HEADER + length > size || entries.size() > 1 << 20) throw new IOException(DAMAGED);
            for (int side : new int[] { u16(table, entry + 2), u16(table, entry) })
                if (side != 0 && side != 0xFFFF) waiting.add(side * 4);
            String name = new String(table.array(), entry + HEADER, length, StandardCharsets.ISO_8859_1);
            boolean plain = !name.equals(".") && !name.equals("..");
            for (char c : name.toCharArray()) plain &= c >= 32 && "<>:\"/\\|?*".indexOf(c) < 0;
            if (!plain || !names.add(name.toLowerCase(Locale.ROOT))) throw new IOException(DAMAGED);
            boolean folder = (table.get(entry + 12) & 0x10) != 0;
            long first = u32(table, entry + 4), bytes = u32(table, entry + 8);
            entries.add(new Entry(prefix + name, bytes == 0 ? 0 : place(first, bytes), bytes, folder));
            if (folder && bytes != 0) walk(first, bytes, prefix + name + "/", depth + 1, open);
        }
        open.remove(at);
    }

    // A disc's program at its root, whatever its case: default.xbe, and Road Rage's E3 2001 demo's (the recompiler's
    // game_file.hpp, kProgramNames). The earlier name where a disc has both.
    static final List<String> PROGRAMS = List.of("default.xbe", "simpsons.xbe");

    // null: this disc has none.
    Entry executable() {
        for (String program : PROGRAMS)
            for (Entry entry : entries)
                if (!entry.folder && entry.path.equalsIgnoreCase(program)) return entry;
        return null;
    }

    long bytes() {
        long all = 0;
        for (Entry entry : entries)
            if (!entry.folder) all += entry.size;
        return all;
    }

    void copy(Entry entry, Path target, LongConsumer wrote) throws IOException {
        ByteBuffer buffer = ByteBuffer.allocate(1 << 20);
        try (OutputStream out = Files.newOutputStream(target, StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
            for (long done = 0; done < entry.size;) {
                if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("Stopped.");
                buffer.clear();
                buffer.limit((int) Math.min(buffer.capacity(), entry.size - done));
                read(entry.offset + done, buffer);
                out.write(buffer.array(), 0, buffer.position());
                done += buffer.position();
                wrote.accept(buffer.position());
            }
        }
    }

    // Every file into a new folder, the root's default.xbe last: a folder without it isn't a whole disc.
    void extract(File folder, LongConsumer progress) throws IOException {
        Path root = Files.createDirectory(folder.toPath());
        long[] done = { 0 };
        LongConsumer wrote = bytes -> progress.accept(done[0] += bytes);
        Entry last = executable();
        for (Entry entry : entries) {
            Path target = root.resolve(entry.path);
            Files.createDirectories(entry.folder ? target : target.getParent());
            if (!entry.folder && entry != last) copy(entry, target, wrote);
        }
        if (last != null) copy(last, root.resolve(last.path), wrote);
    }

    private static final Pattern PART = Pattern.compile("(.*)\\.(\\d{1,3})(\\.x?iso)?", Pattern.CASE_INSENSITIVE);

    // Which part of a split image a file's name says it is; 0: it says none.
    static int part(String name) {
        Matcher part = PART.matcher(name);
        return part.matches() ? Integer.parseInt(part.group(2)) : 0;
    }

    // The order of the chosen files, by their names: a split image's parts are NAME.1.iso, NAME.2.iso..., or
    // NAME.001, NAME.002... One missing, or a file that isn't of the same image, is said.
    static List<Integer> order(List<String> names) throws IOException {
        if (names.size() == 1) return List.of(0);
        Integer[] at = new Integer[names.size()];
        String image = null;
        for (int i = 0; i < names.size(); ++i) {
            Matcher part = PART.matcher(names.get(i));
            String of = part.matches() ? (part.group(1) + "/" + part.group(3)).toLowerCase(Locale.ROOT) : "";
            if (of.isEmpty() || (image != null && !of.equals(image)))
                throw new IOException("Choose one disc image, or all the parts of one: " + names.get(i) + " isn't a part of the same image.");
            image = of;
            int number = Integer.parseInt(part.group(2));
            if (number < 1 || number > at.length || at[number - 1] != null)
                throw new IOException(names.size() + " files are chosen, but they aren't parts 1 to " + names.size()
                    + " of the image. Choose every part of it together, each once.");
            at[number - 1] = i;
        }
        return Arrays.asList(at);
    }
}
