"""Build the Windows publisher or exercise both updater channels in AGENT_OUT_DIR."""
import os
import subprocess
import sys
import time
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
FX = Path(os.environ["WINDIR"]) / "Microsoft.NET/Framework64/v4.0.30319"
REFS = "mscorlib System System.Core System.Net.Http System.IO.Compression System.IO.Compression.FileSystem System.Security System.Xml System.Windows.Forms".split()


def compile_exe(target, main, *options):
    sdk = next(s for s in reversed(subprocess.check_output(["dotnet", "--list-sdks"], text=True).splitlines()) if s.startswith("10."))
    version, base = sdk.split(" [")
    csc = Path(base.rstrip("]")) / version / "Roslyn/bincore/csc.dll"
    kind = "winexe" if main == "Shell" else "exe"
    sources = [HERE.parent / "Updates.cs"]
    if main != "Shell":
        sources.append(HERE / "Release.cs")
    subprocess.run(["dotnet", csc, "/nologo", "/noconfig", "/nostdlib+", f"/target:{kind}", "/optimize+", "/warnaserror+",
                    "/codepage:65001", "/main:Elemia." + main, "/out:" + str(target),
                    *(f"/r:{FX / name}.dll" for name in REFS), *sources, *options], check=True)


def run(*args, cwd=None):
    subprocess.run(args, cwd=cwd, check=True, timeout=30)


def test(root, tool):
    key = "Elemia.Test." + uuid.uuid4().hex
    pub = root / "release.pub"
    player, source, feed = (root / s for s in ["Game Тест", "source", "feed"])
    for folder in player, source, feed:
        folder.mkdir()
    cleanup = root / "Cleanup.exe"
    compile_exe(cleanup, "Checks", HERE / "Checks.cs")
    try:
        run(tool, "key", key, pub)
        pin = pub.read_bytes()
        run(tool, "public", key, pub)
        assert pub.read_bytes() == pin
        for folder, version in [(player, "1.0.0.0"), (source, "1.0.0.1")]:
            info = folder / "Version.cs"
            info.write_text(f'[assembly:System.Reflection.AssemblyVersion("{version}")]')
            compile_exe(folder / "Elemia.exe", "Checks", HERE / "Checks.cs", info, f"/resource:{pub},release.pub")
            for name in ("ArTonelico.exe", "SDL2.dll", "libc++.dll", "libunwind.dll", "libwinpthread-1.dll"):
                (folder / name).write_text(version)
        (source / "saves.txt").write_text("must not ship")
        for channel in ["launcher", "engine"]:
            run(tool, "sign", key, channel, "1.0.0.1", source, feed)
        run(player / "Elemia.exe", "test", key, feed, cwd=player)
        for _ in range(150):
            if (player / "restarted").exists():
                break
            time.sleep(.1)
        assert (player / "restarted").read_text() == "1.0.0.1"
        assert (player / "Elemia.exe").read_bytes() == (source / "Elemia.exe").read_bytes()
        assert not list(player.glob(".elemia-*exe"))
        print("PASS launcher replacement, relaunch and cleanup")
    finally:
        run(cleanup, "drop-test", key)


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] not in ["build", "test", "key", "public", "sign"]:
        sys.exit("tool.py build|test|key|public|sign (inside agent-storage run)")
    out = Path(os.environ["AGENT_OUT_DIR"])
    publisher = out / "Release.exe"
    compile_exe(publisher, "Release")
    if sys.argv[1] == "test":
        test(out, publisher)
    elif sys.argv[1] != "build":
        sys.exit(subprocess.call([publisher, *sys.argv[1:]]))
