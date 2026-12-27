"""Exercise CLI failures before loading guest code; no game files required."""
import pathlib
import subprocess
import sys
import tempfile

mode, executable = sys.argv[1:3]


def run(args, expected, message="", cwd=None):
    result = subprocess.run([executable, *map(str, args)], cwd=cwd, capture_output=True, text=True, timeout=15)
    assert result.returncode == expected, (args, result.returncode, result.stdout, result.stderr)
    assert message in result.stderr + result.stdout, (args, result.stderr)
    return result


if mode not in ("tool", "runner", "runner-options"):
    raise AssertionError(mode)
if mode == "tool":
    for args, message in [
        (["info", "missing", "--typo"], "unsupported option"),
        (["info", "missing", "--any-build", "--any-build"], "duplicate option"),
        (["info", "missing", "--json"], "missing value"),
        (["info", "missing", "--json", "--any-build"], "missing value"),
        (["imports", "missing", "--json", "out"], "unsupported option"),
        (["info", "missing", "extra"], "unexpected positional"),
        (["extract", "missing"], "--out is required"),
        (["lift", "missing"], "--out is required"),
        (["image", "missing"], "one output path"),
        (["image", "missing", "one", "two"], "unexpected positional"),
        (["lift", "missing", "--out", "out", "--range", "20-10"], "increasing"),
        (["lift", "missing", "--out", "out", "--range", "10-10"], "increasing"),
        (["lift", "missing", "--out", "out", "--range", "10-20", "--only", "10"], "mutually exclusive"),
        (["lift", "missing", "--out", "out", "--inline", "2junk"], "invalid inline"),
        (["lift", "missing", "--out", "out", "--only", "junk"], "invalid function"),
        (["unknown-command", "missing"], "unknown command"),
    ]:
        run(args, 2, message)
    run(["--help"], 0, "usage")
    # Global flags must not become the output filename for `image`.
    fixture = pathlib.Path(sys.argv[3])
    with tempfile.TemporaryDirectory() as directory:
        target = pathlib.Path(directory) / "image.bin"
        run(["image", fixture, "--any-build", target], 0, "base")
        assert target.is_file() and target.stat().st_size > 0
        assert not (pathlib.Path(directory) / "--any-build").exists()

        # Another region of a registered game is still an unsupported executable.
        pal = bytearray(fixture.read_bytes())
        pal[0x408:0x40c] = (0x56550041).to_bytes(4, "little")
        pal[0x4a0:0x4a4] = (4).to_bytes(4, "little")
        other = pathlib.Path(directory) / "crash-pal.xbe"
        other.write_bytes(pal)
        result = run(["info", other], 4, "this is not the supported build of Crash Tag Team Racing")
        assert "supported release: Crash Tag Team Racing (USA)" in result.stderr
        assert "Road Rage" not in result.stderr
elif mode == "runner":
    for option in ["--ram-mb", "--audio-channels", "--frames", "--dump-every", "--gpu"]:
        for value in ["1garbage", "-1", "99999999999999999999999999999999999"]:
            run([option, value, "missing"], 2, option)
    run(["--dump-every", "0", "missing"], 2, "positive integer")
    run(["--unknown", "missing"], 2, "unknown option")
    for option in ["--game-dir", "--data-dir", "--dump-frames", "--prepare-shaders", "--dump-audio", "--frames"]:
        run([option], 2, "missing value")
        run([option, "--headless", "missing"], 2, "missing value")
        run([option, "", "missing"], 2, "missing value")
    run([""], 2, "empty game path")
if mode in ("runner", "runner-options"):
    # Options that would be ignored or replaced without a word (any runner,
    # the hand-assembled test programs' too: refused before anything loads).
    run(["--frames", "0", "missing"], 2, "positive integer")
    run(["--frames", "5", "--frames", "6", "missing"], 2, "--frames given twice")
    run(["--data-dir", "a", "--data-dir", "b", "missing"], 2, "--data-dir given twice")
    run(["--press", "", "missing"], 2, "missing value")
    run(["--press", "10:a", "--press-port", "1", "20:b", "missing"], 2, "two scripts for controller port 1")
    run(["--press", "10:a", "--press-port", "2", "20:b", "--dump-every", "5", "missing"], 2, "--dump-frames")
if mode == "runner":
    with tempfile.TemporaryDirectory() as directory:
        (pathlib.Path(directory) / "--test.xbe").write_bytes(b"XBEH!")
        # Getting as far as the hash rejection proves '--' ended option parsing.
        run(["--", "--test.xbe"], 4, "SHA-256", cwd=directory)
print(f"{mode} command validation passed")
