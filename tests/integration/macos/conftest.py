# SPDX-License-Identifier: LGPL-2.1-or-later

from functools import cache
import os
import platform
from pathlib import Path

import pytest

from mac import Install

SUITE = Path(__file__).parent


def pytest_addoption(parser):
    parser.addoption("--manual", action="store_true", help="Include interactive checks (use -s)")


def pytest_ignore_collect(config):
    # Repository-wide discovery must not take control of the mouse and keyboard.
    if config.rootpath != SUITE:
        return True


@pytest.hookimpl(tryfirst=True)
def pytest_collection_modifyitems(config, items):
    for item in items:
        if item.path.parent != SUITE:
            continue
        if not item.get_closest_marker("headless"):
            item.add_marker(pytest.mark.xdist_group("desktop"))
        if platform.system() != "Darwin":
            item.add_marker(pytest.mark.skip(reason="Requires macOS"))
        elif item.get_closest_marker("manual") and not config.getoption("--manual"):
            item.add_marker(pytest.mark.skip(reason="Interactive: run with --manual -s"))


def pytest_sessionstart(session):
    config = session.config
    if config.rootpath != SUITE:
        return
    if config.getoption("numprocesses", default=0) and config.getoption("dist") != "loadgroup":
        raise pytest.UsageError("Use --dist=loadgroup so GUI tests share one worker")


@pytest.fixture(scope="session")
def fc():
    return Install.bundle(
        Path(os.environ.get("FREECAD_APP", "/Applications/FreeCAD.app")).expanduser().absolute()
    )


@pytest.fixture(scope="session")
def restart(fc, tmp_path_factory):
    # Each trigger starts with a separate profile. Share only the finished observations.
    @cache
    def exercise(trigger):
        root = tmp_path_factory.mktemp(trigger)
        return fc.run(root, "restart.exercise", trigger)

    return exercise


@pytest.fixture
def example_file(fc, tmp_path):
    import shutil

    return shutil.copy(fc.home / "share/examples/PartDesignExample.FCStd", tmp_path)


@pytest.fixture
def check():
    def confirm(instruction):
        answer = input(f"\n{instruction}\nPassed? [y/N] ")
        assert answer.strip().lower() == "y", instruction

    return confirm
