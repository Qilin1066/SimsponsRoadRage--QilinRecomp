package io.github.qilin1066.roadrage;

import android.graphics.Rect;
import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.List;
import android.hardware.display.DisplayManager;
import android.view.Display;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.app.GameManager;
import android.os.PowerManager;
import org.libsdl.app.SDLActivity;

public final class GameActivity extends SDLActivity {
    // Which game, by its key: the launcher's choice, which Android keeps with this activity.
    static final String GAME = "qilin.game";

    private Device device;
    private Game game;

    // Opened again from the recent apps after the game was removed, or after an update that needs a new build: there is
    // nothing to start, and the app's own screen says what to do.
    private boolean stale;

    // (SDL calls this first, in onCreate.)
    @Override public void loadLibraries() {
        device = Device.of(this);
        String key = getIntent().getStringExtra(GAME);
        game = key == null ? Game.ROAD_RAGE : Game.find(key);  // (none: begun by a version with no other game)
        if (game == null) throw new UnsatisfiedLinkError("No game was chosen. Start it from the app's own list.");
        stale = !DeviceBuild.ready(device, game);
        if (stale) throw new UnsatisfiedLinkError("The game has to be built first.");  // (SDL starts nothing then)
        keepLog();
        System.load(getMainSharedObject());
        nativeSetenv("XDG_DATA_HOME", getFilesDir().getAbsolutePath());
    }

    // A thumb steering from the screen's edge isn't Android's Back. The whole height may be asked for while the
    // navigation bar is hidden, as SDL has it in a game; Back is then a swipe that brings the bars up, and another.
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (stale) {
            if (isTaskRoot()) startActivity(new android.content.Intent(this, LauncherActivity.class));
            finish();
            return;
        }
        followPictureRate();
        lookAtPower();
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

    // (Android's Back opens and closes the settings menu: the game asks SDL to keep it, window.cpp.)

    // The game's word (d3d.cpp): the pictures a second it shows, 0 for as many as the screen does. The screen's own rate
    // then follows where it can do so unseen: 60 pictures a second on a screen at 90 come unevenly, and one at 120 only
    // empties the battery.
    private static final int PICTURE_RATE = 0x8001;
    private int pictureRate;

    private void askPictureRate() {
        Surface surface = mSurface.getHolder().getSurface();
        if (surface.isValid()) surface.setFrameRate(pictureRate, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
    }

    @Override protected boolean onUnhandledMessage(int command, Object value) {
        if (command != PICTURE_RATE || !(value instanceof Integer)) return false;
        pictureRate = (Integer)value;
        if (mSurface != null) askPictureRate();
        return true;
    }

    // SDL reads the screen's rate only when the surface changes, and the game times its frames by it.
    private float screenRate;
    private final DisplayManager.DisplayListener screens = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int display) {}
        @Override public void onDisplayRemoved(int display) {}
        @Override public void onDisplayChanged(int display) {
            Display screen = getDisplay();
            if (screen == null || screen.getDisplayId() != display || mSurface == null) return;
            float rate = screen.getRefreshRate();
            Rect picture = mSurface.getHolder().getSurfaceFrame(), whole = getWindowManager().getMaximumWindowMetrics().getBounds();
            if (Math.abs(rate - screenRate) < 0.5f || picture.isEmpty() || !mSurface.getHolder().getSurface().isValid()) return;
            screenRate = rate;
            nativeSetScreenResolution(picture.width(), picture.height(), whole.width(), whole.height(),
                getResources().getConfiguration().densityDpi / 160f, rate);
            onNativeResize();
        }
    };

    private static native void nativeNewSurface();  // renderer.cpp

    private void followPictureRate() {
        if (mSurface == null) return;
        mSurface.getHolder().addCallback(new SurfaceHolder.Callback() {
            // A new one after each time away. (SDL's own callback, there first, has put its window on it; its events
            // don't tell the game of a quick switch away and back.)
            @Override public void surfaceCreated(SurfaceHolder holder) {
                askPictureRate();
                nativeNewSurface();
            }
            @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}
            @Override public void surfaceDestroyed(SurfaceHolder holder) {}
        });
        getSystemService(DisplayManager.class).registerDisplayListener(screens, null);
    }

    // Asked by the game every few seconds (window.cpp): the phone's battery saver is on, or the player chose Android's battery
    // mode for this game. The answer is the last look's, so that the game never waits for the system's.
    private volatile boolean powerSaved;
    public boolean savesPower() {
        runOnUiThread(this::lookAtPower);
        return powerSaved;
    }
    private void lookAtPower() {
        PowerManager power = getSystemService(PowerManager.class);
        GameManager games = getSystemService(GameManager.class);
        powerSaved = power != null && power.isPowerSaveMode() || games != null && games.getGameMode() == GameManager.GAME_MODE_BATTERY;
    }

    // Played while another window has the focus: the game is told that it is in front again (PlayFocus).
    private final PlayFocus focus = new PlayFocus();
    private boolean resumed;

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
    }

    @Override protected void onPause() {
        resumed = false;
        super.onPause();
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        focus.system(hasFocus);
    }

    private void playedHere() {
        if (!stale && resumed && mSDLThread != null && focus.input()) nativeFocusChanged(true);
    }

    @Override public boolean dispatchTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) playedHere();
        return super.dispatchTouchEvent(event);
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_DOWN) playedHere();
        return super.dispatchKeyEvent(event);
    }

    // (A stick or cross pad pushed well over: one at rest drifts.)
    private static final int[] STICK_AXES = {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y};
    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_MOVE && event.isFromSource(InputDevice.SOURCE_JOYSTICK))
            for (int axis : STICK_AXES)
                if (Math.abs(event.getAxisValue(axis)) > 0.5f) {
                    playedHere();
                    break;
                }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override protected void onDestroy() {
        // SDL gives the game a second to end, and then its process is ended below: a save or the settings still being
        // written were cut off.
        Thread running = mSDLThread;
        if (running != null && running.isAlive()) {
            nativeSendQuit();
            try {
                running.join(5000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
        getSystemService(DisplayManager.class).unregisterDisplayListener(screens);
        super.onDestroy();
        if (isFinishing()) android.os.Process.killProcess(android.os.Process.myPid());
    }
}
