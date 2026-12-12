"""Generate local fixtures and exercise the actual Nebulens desktop window."""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from TimelapseCliTests import write_dng


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("window_tests", type=Path, help="path to NebulensWindowTests")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="nebulens-window-", dir=Path.cwd()) as temp:
        root = Path(temp).resolve()
        home = root / "home"
        home.mkdir()
        write_dng(root / "first.dng", capture_second=10, shift=0, orientation=1)
        write_dng(root / "second.dng", capture_second=12, shift=5, orientation=1)
        for index in range(3):
            write_dng(root / f"ground-{index}.dng", capture_second=index + 1,
                      shift=0, orientation=1, with_stars=False)
        (root / "retired.nebprint").write_text("retired file type\n", encoding="ascii")
        env = dict(os.environ, HOME=str(home), CFFIXED_USER_HOME=str(home),
                   USERPROFILE=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_CACHE_HOME=str(home / "cache"), XDG_DATA_HOME=str(home / "data"),
                   TMPDIR=str(root), TEMP=str(root), TMP=str(root))
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
        try:
            subprocess.run([str(args.window_tests.resolve()), str(root)],
                           env=env, check=True, timeout=120)
        except subprocess.TimeoutExpired:
            parser.exit(1, "NebulensWindowTests timed out\n")
        except subprocess.CalledProcessError as error:
            parser.exit(1, f"NebulensWindowTests exited with status {error.returncode}\n")
        except OSError as error:
            parser.exit(1, f"Could not start NebulensWindowTests: {error}\n")


if __name__ == "__main__":
    main()
