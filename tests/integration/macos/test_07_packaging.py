# SPDX-License-Identifier: LGPL-2.1-or-later

import os
from pathlib import Path
import plistlib
import subprocess
from tempfile import TemporaryDirectory

import pytest

from mac import BREW, SYSTEM_PATH, Install, isolated_command, required


def launch_copy(fc, tmp_path, parent, name="FreeCAD.app"):
    # Never replace an installed app, even on a shared release test machine.
    with TemporaryDirectory(prefix="FC-", dir=parent) as folder:
        dest = Path(folder) / name
        subprocess.run(["cp", "-cR", fc.app, dest], check=True, timeout=180)
        result = Install.bundle(dest).run(tmp_path, "core.model")
        assert Path(result["exe"]).samefile(dest / "Contents/MacOS/FreeCAD")
        assert result["name"] == "FreeCAD"


def test_system_install(fc, tmp_path):
    # Open a copy installed in the system Applications folder.
    if not os.access("/Applications", os.W_OK):
        pytest.skip("No write access to /Applications")
    launch_copy(fc, tmp_path, "/Applications")


def test_user_install(fc, tmp_path):
    # Open a copy installed in the current user's Applications folder.
    parent = Path.home() / "Applications"
    parent.mkdir(exist_ok=True)
    launch_copy(fc, tmp_path, parent)


def test_renamed_app(fc, tmp_path):
    # Rename the app to FreeCAD Weekly and launch it from a path with spaces.
    launch_copy(fc, tmp_path, tmp_path, "FreeCAD Weekly.app")


def test_unicode_location(fc, tmp_path):
    # Open a copy from a folder with non-ASCII characters.
    parent = tmp_path / "模型 – München"
    parent.mkdir()
    launch_copy(fc, tmp_path, parent)


def test_isolated_copy(fc, tmp_path):
    # Run a moved app with the original app, build tree and Homebrew inaccessible.
    if not Path("/usr/bin/sandbox-exec").exists():
        pytest.skip("Requires macOS sandbox-exec")
    build = required("FREECAD_BUILD_ROOT")
    assert build.is_dir()
    with TemporaryDirectory(dir=tmp_path) as folder:
        copy = Install.bundle(Path(folder) / "Moved 模型.app")
        subprocess.run(["cp", "-cR", fc.app, copy.app], check=True, timeout=180)
        result = copy.run(
            tmp_path / "profile", "engineering.relocated", command=isolated_command(fc.app)
        )
        assert Path(result["exe"]).samefile(copy.exe)


def test_clean_environment(fc, tmp_path):
    # Start through LaunchServices with only system executables on PATH.
    assert fc.run(tmp_path, "core.model", env={"PATH": SYSTEM_PATH})["title"]


def test_homebrew_first(fc, tmp_path):
    # Put Homebrew first on PATH and check that the bundle still finds its own tools.
    if not (BREW / "bin/brew").exists():
        pytest.skip("Homebrew not installed")
    tools = fc.run(tmp_path, "core.tools", env={"PATH": f"{BREW}/bin:{SYSTEM_PATH}"})
    for name, path in tools.items():
        assert path and Path(path).samefile(fc.home / "bin" / name), (name, path)


def test_foreign_python(fc, tmp_path):
    # Ensure a foreign Python configuration cannot break the app or its child interpreter.
    foreign = tmp_path / "foreign"
    foreign.mkdir()
    (foreign / "numpy.py").write_text("raise ImportError('foreign Python on sys.path')")
    env = dict(PYTHONPATH=str(foreign), PYTHONHOME=str(foreign))
    assert fc.run(tmp_path, "core.python", direct=fc.exe, env=env) == "6"


def test_unrelated_working_dir(fc, tmp_path):
    # Open the app from a fresh working directory outside the installation.
    assert fc.run(tmp_path, "core.model", direct=fc.exe)["title"]


def test_read_only_volume(fc, tmp_path):
    # Launch and edit a document without write access to the app volume.
    image = tmp_path / "FreeCAD.dmg"
    mount = tmp_path / "mounted"
    subprocess.run(
        ["hdiutil", "create", "-quiet", "-srcfolder", fc.app, "-format", "UDRO", image],
        check=True,
        timeout=420,
    )
    subprocess.run(
        ["hdiutil", "attach", "-quiet", "-readonly", "-nobrowse", "-mountpoint", mount, image],
        check=True,
        timeout=90,
    )
    try:
        assert os.statvfs(mount).f_flag & os.ST_RDONLY
        copy = Install.bundle(mount / fc.app.name)
        assert copy.run(tmp_path / "profile", "core.reopen") == pytest.approx(4200)
    finally:
        subprocess.run(["hdiutil", "detach", mount], check=True, timeout=60)
        image.unlink()


@pytest.mark.headless
def test_signature(fc):
    # Verify the app signature including nested code and extensions.
    subprocess.run(
        ["codesign", "--verify", "--deep", "--strict", "--verbose=1", fc.app],
        check=True,
        timeout=180,
    )


def test_side_by_side(fc, tmp_path):
    # Open stable and weekly builds together and check that each runs from its own bundle.
    other = required("FREECAD_STABLE_APP")
    assert not other.samefile(fc.app)
    release = plistlib.loads((other / "Contents/Info.plist").read_bytes())
    result = fc.run(tmp_path, "platform_checks.side_by_side", str(other))
    assert result["stable_id"] == release["CFBundleIdentifier"]
    assert Path(result["exe"]).samefile(fc.exe)
