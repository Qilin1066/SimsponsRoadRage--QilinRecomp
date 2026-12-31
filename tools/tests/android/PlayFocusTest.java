package io.github.qilin1066.roadrage;

// When a touch or a press has to give the game its controls back.
final class PlayFocusTest {
    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    public static void main(String[] args) {
        PlayFocus focus = new PlayFocus();
        check(!focus.input(), "in front from the start");
        focus.system(false);
        check(focus.input(), "a touch under another window's focus tells the game");
        check(!focus.input(), "once");
        focus.system(false);
        focus.system(true);
        check(!focus.input(), "the system told it already");
        System.out.println("PlayFocusTest: passed");
    }
}
