package io.github.qilin1066.roadrage;

import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.widget.Toast;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import org.libsdl.app.SDLActivity;

public final class GameActivity extends SDLActivity {
    private long backPressed;

    @Override public void loadLibraries() {
        keepLog();
        System.load(getMainSharedObject());
        nativeSetenv("XDG_DATA_HOME", getFilesDir().getAbsolutePath());
    }

    // The game's messages to a file, the last run's kept beside it: an app's own output goes nowhere on Android, so
    // "Save troubleshooting log" had nothing of the game.
    private void keepLog() {
        File log = LauncherActivity.gameLog(this);
        try {
            Files.createDirectories(log.getParentFile().toPath());
            if (log.length() > 0)
                Files.move(log.toPath(), LauncherActivity.previousGameLog(this).toPath(), StandardCopyOption.REPLACE_EXISTING);
            FileDescriptor file = Os.open(log.getPath(), OsConstants.O_WRONLY | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
            Os.dup2(file, OsConstants.STDOUT_FILENO);
            Os.dup2(file, OsConstants.STDERR_FILENO);
            Os.close(file);
        } catch (IOException | ErrnoException e) {
            Log.w("QilinGame", "Cannot keep the game's log", e);
        }
    }

    @Override protected String getMainSharedObject() {
        return DeviceBuild.library(this).getAbsolutePath();
    }

    @Override protected String[] getArguments() {
        return new String[] { LauncherActivity.gameFolder(this).getAbsolutePath() };
    }

    // Android's Back (a swipe from the screen's edge, easily made holding a handheld) ended the game at once.
    @Override public void onBackPressed() {
        long now = SystemClock.elapsedRealtime();
        if (mBrokenLibraries || (backPressed != 0 && now - backPressed < 3000)) {
            super.onBackPressed();
            return;
        }
        backPressed = now;
        Toast.makeText(this, "Go back again to leave the game. What you haven't saved is lost.", Toast.LENGTH_SHORT).show();
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        if (isFinishing()) android.os.Process.killProcess(android.os.Process.myPid());
    }
}
