package io.github.qilin1066.roadrage;

import android.content.ContentResolver;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import java.io.ByteArrayInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

// The disc the player chose into the app: which game it is and whether there's room for it are settled from its
// default.xbe and its list of files, before gigabytes are copied.
final class Importer {
    private static final long STEP = 64L << 20;  // how much is copied between two messages

    private Importer() {}

    static Game folder(Device device, ContentResolver resolver, Uri tree, Consumer<String> say) throws IOException, InterruptedException {
        return DeviceBuild.importDisc(device, (staged, probe) -> {
            say.accept("Looking at the chosen folder…");
            String disc = DocumentTree.discFolder(resolver, tree, DocumentsContract.getTreeDocumentId(tree));
            Files.createDirectories(probe.toPath());
            for (DocumentTree.Entry entry : DocumentTree.children(resolver, tree, disc, true))
                if (!entry.folder && entry.name.equalsIgnoreCase("default.xbe"))
                    DocumentTree.copyFile(resolver, DocumentsContract.buildDocumentUriUsingTree(tree, entry.id),
                        new File(probe, "default.xbe"), STEP, total -> {});
            Game game = DeviceBuild.checkGame(device, probe);
            DeviceBuild.needSpace(device, device.shared, DocumentTree.size(resolver, tree, disc), "The disc's files need");
            DocumentTree.copy(resolver, tree, disc, staged, 0, true, STEP,
                total -> say.accept("Copying " + game + "… " + (total >> 20) + " MB copied"));
        }, say);
    }

    static Game image(Device device, ContentResolver resolver, List<Uri> chosen, Consumer<String> say) throws IOException, InterruptedException {
        List<ParcelFileDescriptor> files = new ArrayList<>();
        List<FileChannel> channels = new ArrayList<>();
        try {
            List<String> names = new ArrayList<>();
            for (Uri uri : chosen) names.add(DocumentTree.fileName(resolver, uri));
            boolean readable = true;
            for (int i : DiscImage.order(names)) {
                ParcelFileDescriptor file = resolver.openFileDescriptor(chosen.get(i), "r");
                if (file == null) throw new IOException("Cannot open the chosen file.");
                files.add(file);
                readable &= file.getStatSize() >= 0;
                channels.add(new FileInputStream(file.getFileDescriptor()).getChannel());
            }
            // A provider that only streams its files (some cloud storage): copied here whole first.
            if (!readable) return streamed(device, resolver, chosen, say);
            return image(device, channels, say);
        } finally {
            for (FileChannel channel : channels) channel.close();
            for (ParcelFileDescriptor file : files) file.close();
        }
    }

    // `parts` in order.
    static Game image(Device device, List<FileChannel> parts, Consumer<String> say) throws IOException, InterruptedException {
        return DeviceBuild.importDisc(device, (staged, probe) -> {
            say.accept("Looking at the disc image…");
            Files.createDirectories(probe.toPath());
            DiscImage disc;
            try {
                disc = new DiscImage(parts);
            } catch (DiscImage.NotXboxException e) {
                // Its start is enough to tell a zip, another console's disc and so on (xiso.cpp's format_of).
                File start = new File(probe, "chosen.iso");
                try (InputStream in = new ByteArrayInputStream(start(parts.get(0)))) { Files.copy(in, start.toPath()); }
                DeviceBuild.checkGame(device, start);
                throw e;
            }
            DiscImage.Entry executable = disc.executable();
            if (executable == null) throw new IOException("This Xbox disc image has no default.xbe, so there's no game in it.");
            if (executable.size > 64 << 20) throw new IOException("This disc's default.xbe is too large for an Xbox: the image is damaged.");
            disc.copy(executable, new File(probe, "default.xbe").toPath(), size -> {});
            Game game = DeviceBuild.checkGame(device, probe);
            DeviceBuild.needSpace(device, device.shared, disc.bytes(), "The disc's files need");
            long[] shown = { 0 };
            disc.extract(staged, total -> {
                if (total / STEP == shown[0]) return;
                shown[0] = total / STEP;
                say.accept("Copying " + game + "… " + (total >> 20) + " MB of " + (disc.bytes() >> 20) + " MB copied");
            });
        }, say);
    }

    private static byte[] start(FileChannel file) throws IOException {
        ByteBuffer out = ByteBuffer.allocate((int) Math.min(file.size(), 64 << 10));
        while (out.hasRemaining())
            if (file.read(out, out.position()) <= 0) throw new EOFException("The chosen file could not be read.");
        return out.array();
    }

    // The image copied beside the folder it is extracted to by the recompiler, then removed.
    private static Game streamed(Device device, ContentResolver resolver, List<Uri> chosen, Consumer<String> say)
            throws IOException, InterruptedException {
        if (chosen.size() > 1)
            throw new IOException("The app these files are in can't be read a part at a time. Copy all the parts to this device first, then choose them there.");
        return DeviceBuild.importDisc(device, (staged, probe) -> {
            Files.createDirectories(probe.toPath());
            Uri image = chosen.get(0);
            File copy = new File(probe, "chosen.iso");
            DeviceBuild.needSpace(device, device.shared, DocumentTree.size(resolver, image), "Copying the disc image here needs");
            DocumentTree.copyFile(resolver, image, copy, STEP, total -> say.accept("Copying the disc image… " + (total >> 20) + " MB copied"));
            Game game = DeviceBuild.checkGame(device, copy);
            say.accept("Extracting " + game + "…");
            DeviceBuild.extract(device, copy, staged);
        }, say);
    }
}
