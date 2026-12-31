package io.github.qilin1066.roadrage;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

// The Android app's disc image reader on small images made here: DiscImageTest <empty folder>
// (tools/tests/android/run.sh). With a real image as well, lists and extracts it: ... <empty folder> <image>...
final class DiscImageTest {
    private static final int SECTOR = 2048;

    // An entry of a folder's table; `right` is the next one's place, 0 for the last.
    private static void entry(ByteBuffer table, String name, int right, int sector, int size, boolean folder) {
        int start = table.position();
        table.putShort((short) 0).putShort((short) (right / 4)).putInt(sector).putInt(size).put((byte) (folder ? 0x10 : 0))
            .put((byte) name.length()).put(name.getBytes());
        while (table.position() % 4 != 0) table.put((byte) 0xFF);
        if (right != 0 && table.position() != right) throw new AssertionError(name + " ends at " + table.position() + ", not " + (start + right));
    }

    // The game partition: `xbe` as Default.xbe, art/a.bin (3000 bytes of 7), an empty folder and an empty file.
    static byte[] disc(byte[] xbe) { return disc("Default.xbe", xbe); }

    private static byte[] disc(String program, byte[] xbe) {
        int xbeSectors = (xbe.length + SECTOR - 1) / SECTOR;
        ByteBuffer disc = ByteBuffer.allocate((38 + xbeSectors) * SECTOR).order(ByteOrder.LITTLE_ENDIAN);
        byte[] magic = "MICROSOFT*XBOX*MEDIA".getBytes();
        disc.position(32 * SECTOR);
        disc.put(magic).putInt(33).putInt(SECTOR);
        disc.position(33 * SECTOR - magic.length);
        disc.put(magic);
        ByteBuffer root = ByteBuffer.allocate(SECTOR).order(ByteOrder.LITTLE_ENDIAN);
        entry(root, program, 28, 38, xbe.length, false);
        entry(root, "art", 48, 34, SECTOR, true);
        entry(root, "empty", 68, 0, 0, true);
        entry(root, "none.txt", 0, 0x7FFFFFF, 0, false);
        while (root.hasRemaining()) root.put((byte) 0xFF);
        disc.position(33 * SECTOR).put(root.array());
        ByteBuffer art = ByteBuffer.allocate(SECTOR).order(ByteOrder.LITTLE_ENDIAN);
        entry(art, "a.bin", 0, 35, 3000, false);
        while (art.hasRemaining()) art.put((byte) 0xFF);
        disc.position(34 * SECTOR).put(art.array());
        byte[] data = new byte[3000];
        Arrays.fill(data, (byte) 7);
        disc.position(35 * SECTOR).put(data);
        disc.position(38 * SECTOR).put(xbe);
        return disc.array();
    }

    private static List<FileChannel> open(Path... files) throws IOException {
        List<FileChannel> parts = new ArrayList<>();
        for (Path file : files) parts.add(FileChannel.open(file));
        return parts;
    }

    private static void close(List<FileChannel> parts) throws IOException {
        for (FileChannel part : parts) part.close();
    }

    private static String refused(Path folder, byte[] image) throws IOException {
        Path file = Files.write(folder.resolve("bad.iso"), image);
        List<FileChannel> parts = open(file);
        try {
            new DiscImage(parts);
            return "";
        } catch (IOException e) {
            return e.getMessage();
        } finally {
            close(parts);
        }
    }

    private static void check(String what, Path into, Path... files) throws IOException {
        List<FileChannel> parts = open(files);
        DiscImage image = new DiscImage(parts);
        SaveBackupTest.same(what + ": size", image.bytes(), 5003L);
        image.extract(into.toFile(), total -> {});
        SaveBackupTest.same(what + ": default.xbe", Files.readString(into.resolve("Default.xbe")).substring(0, 3), "xbe");
        byte[] data = Files.readAllBytes(into.resolve("art/a.bin"));
        SaveBackupTest.same(what + ": a file in a folder", data.length == 3000 && data[0] == 7 && data[2999] == 7, true);
        SaveBackupTest.same(what + ": an empty file", Files.size(into.resolve("none.txt")), 0L);
        SaveBackupTest.same(what + ": an empty folder", Files.isDirectory(into.resolve("empty")), true);
        close(parts);
    }

    public static void main(String[] arguments) throws Exception {
        Path folder = Files.createDirectories(Path.of(arguments[0]));
        if (arguments.length > 1) {
            Path[] files = new Path[arguments.length - 1];
            for (int i = 0; i < files.length; ++i) files[i] = Path.of(arguments[i + 1]);
            List<FileChannel> parts = open(files);
            DiscImage image = new DiscImage(parts);
            image.extract(new File(folder.toFile(), "disc"), total -> {});
            System.out.println(image.entries.size() + " entries, " + image.bytes() + " bytes");
            close(parts);
            return;
        }
        byte[] xbe = Arrays.copyOf("xbe".getBytes(), 2003);
        byte[] disc = disc(xbe);
        check("a plain image", folder.resolve("plain"), Files.write(folder.resolve("disc.iso"), disc));
        // Road Rage's E3 2001 demo: its program by its own name.
        List<FileChannel> demo = open(Files.write(folder.resolve("demo.iso"), disc("Simpsons.xbe", xbe)));
        SaveBackupTest.same("another program's name", new DiscImage(demo).executable().path, "Simpsons.xbe");
        close(demo);
        // Split in the middle of a.bin and of the folder's table.
        int first = 33 * SECTOR + 10, second = 35 * SECTOR + 100;
        check("a split image", folder.resolve("split"), Files.write(folder.resolve("disc.1.iso"), Arrays.copyOfRange(disc, 0, first)),
            Files.write(folder.resolve("disc.2.iso"), Arrays.copyOfRange(disc, first, second)),
            Files.write(folder.resolve("disc.3.iso"), Arrays.copyOfRange(disc, second, disc.length)));
        ByteArrayOutputStream whole = new ByteArrayOutputStream();
        whole.write(new byte[0x02080000]);
        whole.write(disc);
        check("a whole disc's dump", folder.resolve("whole"), Files.write(folder.resolve("whole.iso"), whole.toByteArray()));

        SaveBackupTest.same("another file", refused(folder, "PK, a zip".getBytes()), "This isn't an Xbox disc image.");
        SaveBackupTest.same("cut short", refused(folder, Arrays.copyOf(disc, 36 * SECTOR)).startsWith("The disc image is cut short"), true);
        byte[] loop = disc.clone();
        loop[33 * SECTOR + 28] = 7;  // art's left is itself
        SaveBackupTest.same("a loop", refused(folder, loop), "The disc image is damaged. Copy or make it again.");
        byte[] nested = disc.clone();
        nested[34 * SECTOR + 12] = 0x10;  // a.bin is a folder, in art's own sector
        nested[34 * SECTOR + 4] = 34;
        nested[34 * SECTOR + 8] = 0;
        nested[34 * SECTOR + 9] = 8;
        SaveBackupTest.same("a folder in itself", refused(folder, nested), "The disc image is damaged. Copy or make it again.");
        byte[] outside = disc.clone();
        System.arraycopy("../..".getBytes(), 0, outside, 34 * SECTOR + 14, 5);
        SaveBackupTest.same("a path outside", refused(folder, outside), "The disc image is damaged. Copy or make it again.");

        SaveBackupTest.same("one file, any name", DiscImage.order(List.of("x")), List.of(0));
        SaveBackupTest.same("a later part alone", DiscImage.part("Road Rage.2.iso") + " " + DiscImage.part("a.iso.003") + " " + DiscImage.part("a.iso"), "2 3 0");
        SaveBackupTest.same("parts in any order", DiscImage.order(List.of("A.2.iso", "a.1.ISO")), List.of(1, 0));
        SaveBackupTest.same("numbered parts", DiscImage.order(List.of("a.iso.001", "a.iso.003", "a.iso.002")), List.of(0, 2, 1));
        for (List<String> wrong : List.of(List.of("a.1.iso", "a.3.iso"), List.of("a.1.iso", "b.2.iso"), List.of("a.iso", "b.iso"), List.of("a.1.iso", "a.1.iso"))) {
            String said = "";
            try {
                DiscImage.order(wrong);
            } catch (IOException e) {
                said = e.getMessage();
            }
            SaveBackupTest.same(wrong + " refused", said.isEmpty(), false);
        }
        System.out.println("DiscImage: ok");
    }
}
