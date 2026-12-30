"""Build the optional single-file Windows frontend, independently of PLAYER."""
import argparse
import os
from pathlib import Path
from release.tool import FX, compile_exe, run

HERE = Path(__file__).resolve().parent
WPF = [f'/r:{FX / "WPF" / name}.dll' for name in ('WindowsBase', 'PresentationCore', 'PresentationFramework')]
WPF += [f'/r:{FX / "System.Xaml.dll"}']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=os.getenv('AGENT_OUT_DIR'), required='AGENT_OUT_DIR' not in os.environ)
    parser.add_argument('--key', type=Path, default=HERE / 'release.pub', help='Public CSP blob (not a private key)')
    parser.add_argument('--test', type=Path, metavar='PLAYER', help='Open the real UI off-screen and validate installed editions')
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    target = out / 'Elemia.exe'
    if target.exists() or (args.test and any(out.iterdir())):
        parser.error('Use a clean output directory')
    compile_exe(target, 'Shell', HERE / 'Shell.cs', HERE / 'Atmosphere.cs', *WPF, '/platform:x64', '/deterministic+',
                f'/win32icon:{HERE / "Mark.ico"}', f'/win32manifest:{HERE / "app.manifest"}',
                f'/resource:{args.key},release.pub', *(f'/resource:{HERE / name},{name}' for name in ('Shell.xaml', 'SolCiel.jpg', 'Mist.png')))
    if args.test:
        test = out / 'Interface.exe'
        compile_exe(test, 'Interface', HERE / 'release/Interface.cs', *WPF)
        run(test, args.test.resolve(), cwd=out)
    print(target)


if __name__ == '__main__':
    main()
