package io.github.qilin1066.roadrage;

// Whether the game has been told that it is in front. Another window can keep Android's focus while the player plays (a
// handheld's floating panel, a chat bubble, the other half of a split screen), and the game took no control for as long.
// A touch or a press reaches a window only when it is meant for it, so one that arrives puts the game in front again.
final class PlayFocus {
    private boolean told = true;

    void system(boolean has) { told = has; }

    // A touch or a press came: whether the game must be told that it is in front.
    boolean input() {
        if (told) return false;
        return told = true;
    }
}
