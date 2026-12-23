package io.github.qilin1066.roadrage;

import android.content.Context;
import java.io.File;
import java.io.IOException;
import java.nio.file.Path;
import java.util.List;

final class DeviceRecipe {
    private DeviceRecipe() {}

    static File input(Context context) { return LauncherActivity.gameFolder(context); }
    static File identityFile(Context context) {
        File folder = input(context), found = LauncherActivity.executable(folder);
        return found != null ? found : new File(folder, "default.xbe");
    }
    static List<String> compilerFlags() { return List.of(); }

    static void checkDisc(Context context, Path work, File disc) throws IOException, InterruptedException {
        DeviceBuild.runQilin(context, work, "Disc check", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "identify", disc.getPath(), "--json", "--build", "The Simpsons: Road Rage (USA)"));
    }

    // A disc image's files into a new folder (the recompiler's own extractor, as the desktop downloads use).
    static void extract(Context context, Path work, File image, File folder) throws IOException, InterruptedException {
        DeviceBuild.runQilin(context, work, "Disc extraction", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "extract", image.getPath(), "--out", folder.getPath()));
    }

    static void generate(Context context, File disc, Path kit, Path stage, Path output)
            throws IOException, InterruptedException {
        DeviceBuild.runQilin(context, stage, "Game recompiler", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "lift", disc.getPath(), "--out", output.toString()));
    }
}
