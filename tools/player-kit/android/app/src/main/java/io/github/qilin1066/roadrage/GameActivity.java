package io.github.qilin1066.roadrage;

import android.graphics.Rect;
import android.os.Bundle;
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
import java.util.List;
import org.libsdl.app.SDLActivity;

public final class GameActivity extends SDLActivity {
    // Which game, by its key: the launcher's choice, which Android keeps with this activity.
    static final String GAME = "qilin.game";

    private Device device;
    private Game game;
    private long backPressed;

    // (SDL calls this first, in onCreate.)
    @Override public void loadLibraries() {
        device = Device.of(this);
        String key = getIntent().getStringExtra(GAME);
        game = key == null ? Game.ROAD_RAGE : Game.find(key);  // (none: begun by a version with no other game)
        if (game == null) throw new UnsatisfiedLinkError("No game was chosen. Start it from the app's own list.");
        keepLog();
        System.load(getMainSharedObject());
        nativeSetenv("XDG_DATA_HOME", getFilesDir().getAbsolutePath());
    }

    // A thumb steering from the screen's edge isn't Android's Back. The whole height may be asked for while the
    // navigation bar is hidden, as SDL has it in a game; Back is then a swipe that brings the bars up, and another.
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().getDecorView().addOnLayoutChangeListener((view, left, top, right, bottom, l, t, r, b) ->
            view.setSystemGestureExclusionRects(List.of(new Rect(0, 0, right - left, bottom - top))));
    }

    // The game's messages to a file, the last run's kept beside it: an app's own output goes nowhere on Android, so
    // "Save troubleshooting log" had nothing of the game.
    private void keepLog() {
        File log = game.log(getFilesDir());
        try {
            Files.createDirectories(log.getParentFile().toPath());
            if (log.length() > 0)
                Files.move(log.toPath(), game.previousLog(getFilesDir()).toPath(), StandardCopyOption.REPLACE_EXISTING);
            FileDescriptor file = Os.open(log.getPath(), OsConstants.O_WRONLY | OsConstants.O_CREAT | OsConstants.O_TRUNC, 0600);
            Os.dup2(file, OsConstants.STDOUT_FILENO);
            Os.dup2(file, OsConstants.STDERR_FILENO);
            Os.close(file);
        } catch (IOException | ErrnoException e) {
            Log.w("QilinGame", "Cannot keep the game's log", e);
        }
    }

    @Override protected String getMainSharedObject() {
        return DeviceBuild.library(device, game).getAbsolutePath();
    }

    @Override protected String[] getArguments() {
        return new String[] { DeviceBuild.disc(device, game).getAbsolutePath() };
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
