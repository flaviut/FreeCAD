# SPDX-License-Identifier: LGPL-2.1-or-later

from pathlib import Path

import pytest

from mac import drag_document


@pytest.fixture
def example(fc):
    return str(fc.home / "share/examples/PartDesignExample.FCStd")


def test_finder_launch(fc, tmp_path):
    # Open FreeCAD through LaunchServices and check its main window.
    assert fc.run(tmp_path, "core.startup")["title"]


def test_terminal_launch(fc, tmp_path):
    # Launch the GUI directly from Terminal.
    assert Path(fc.run(tmp_path, "core.startup", direct=fc.exe)["exe"]).samefile(fc.exe)


def test_compatibility_link(fc, tmp_path):
    # Start the GUI through the old bin/freecad entry point.
    result = fc.run(tmp_path, "core.startup", direct=fc.home / "bin/freecad")
    assert Path(result["exe"]).samefile(fc.exe)


def test_double_click_closed(fc, tmp_path, example):
    # Ask macOS to open a document in a new FreeCAD instance.
    fc.run(tmp_path, "core.finder", example, "closed", documents=[example])


def test_double_click_running(fc, tmp_path, example):
    # Ask macOS to open another document and check the existing process receives it.
    fc.run(tmp_path, "core.finder", example, "running")


def test_drop_on_dock(fc, tmp_path, example_file):
    fc.run(
        tmp_path / "profile",
        "core.desktop",
        str(example_file),
        desktop=lambda pid: drag_document(Path(example_file), fc.app, pid),
    )


def test_save_reopen(fc, tmp_path):
    # Save a new model, close it and check its geometry after reopening.
    assert fc.run(tmp_path, "core.reopen") == pytest.approx(4200)


def test_workbenches(fc, tmp_path):
    # Activate every shipped workbench and check that the expected tools load.
    fc.run(tmp_path, "core.workbenches")
