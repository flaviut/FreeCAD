# SPDX-License-Identifier: LGPL-2.1-or-later

import os
from pathlib import Path
import shutil
import subprocess

import pytest

from mac import Install, environment, output, required


def unbundled(variable):
    exe = required(variable)
    return Install(exe, exe.resolve().parent.parent)


@pytest.fixture(scope="module")
def native(fc, tmp_path_factory):
    if os.getenv("FREECAD_NATIVE_APP"):
        app = required("FREECAD_NATIVE_APP")
    else:
        # Native CMake installs put lib, Mod and share beside MacOS, not in Resources.
        prefix = unbundled("FREECAD_BREW").home
        app = tmp_path_factory.mktemp("native") / "FreeCAD.app"
        contents = app / "Contents"
        subprocess.run(["ditto", prefix, contents], check=True, timeout=90)
        shutil.copy(fc.app / "Contents/Info.plist", contents)
        (contents / "Resources").mkdir(exist_ok=True)
        for icon in fc.home.glob("*.icns"):
            shutil.copy(icon, contents / "Resources")
    return Install(app / "Contents/MacOS/FreeCAD", app / "Contents", app)


@pytest.fixture(scope="module", params=["conda", "homebrew", "development", "native"])
def layout(request, fc):
    if request.param == "conda":
        return fc
    if request.param == "native":
        return request.getfixturevalue("native")
    if request.param == "homebrew":
        brew = unbundled("FREECAD_BREW")
        assert brew.exe.is_symlink()
        return brew
    return unbundled("FREECAD_DEV")


@pytest.mark.headless
def test_python_import(fc, tmp_path):
    # Import FreeCAD from an external Python process and create a solid.
    code = f"""import sys
sys.path.insert(0, {str(fc.home / 'lib')!r})
import FreeCAD, Part
print(Part.makeBox(2, 3, 4).Volume)
"""
    value = output(
        fc.home / "bin/python",
        "-I",
        "-B",
        "-c",
        code,
        cwd=tmp_path,
        env={**os.environ, **environment(tmp_path)},
    )
    assert float(value.splitlines()[-1]) == pytest.approx(24)


def test_startup_and_modeling(layout, tmp_path):
    model = layout.run(tmp_path, "core.model")
    assert model["title"]
    assert Path(model["exe"]).samefile(layout.exe)
    if layout.app:
        assert Path(model["home"]).samefile(layout.home)
    assert model["workbench"] == "PartWorkbench"
    assert model["volume"] == pytest.approx(1000)


def test_restart(layout, fc, restart, tmp_path):
    if layout == fc:
        data = restart("preferences")
    else:
        data = layout.run(tmp_path, "restart.exercise", "preferences")
    assert Path(data["after"]["exe"]).samefile(layout.exe)
    assert data["after"]["pid"] != data["before"]["pid"]
    assert data["after"]["graph"] > 0


@pytest.mark.parametrize("layout", ["homebrew", "development", "native"], indirect=True)
def test_non_conda_environment(layout, tmp_path):
    # Check that non-Conda builds leave the caller's environment intact.
    result = layout.run(
        tmp_path, "core.startup", env={"PREFIX": "original", "SSL_CERT_FILE": "original"}
    )
    assert result["prefix"] == result["cert"] == "original"
