# SPDX-License-Identifier: LGPL-2.1-or-later

import importlib
import json
import os
import time
import traceback
from pathlib import Path

import FreeCAD as App
import FreeCADGui as Gui
from PySide6 import QtCore, QtWidgets

app = QtWidgets.QApplication.instance()
window = Gui.getMainWindow()
RESTART = object()


def until(predicate, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        app.processEvents()
        value = predicate()
        if value:
            return value
        time.sleep(0.03)
    raise TimeoutError(f"{predicate} not satisfied; dialog: {app.activeModalWidget()}")


def publish(root, **data):
    temp = root / "result.tmp"
    temp.write_text(json.dumps(dict(pid=os.getpid(), **data)))
    temp.replace(root / "result.json")


def later(callback, delay=250):
    def invoke():
        try:
            callback()
        except Exception:
            publish(Path(os.environ["FREECAD_USER_TEMP"]), error=traceback.format_exc())

    QtCore.QTimer.singleShot(delay, invoke)


def start(directory, case, params):
    root = Path(directory)

    def run():
        assert Path(App.getUserAppDataDir()).resolve().is_relative_to(root)
        assert window.isVisible()
        module, operation = case.split(".")
        value = getattr(importlib.import_module(module), operation)(root, *params)
        if value is RESTART:
            return
        for name in list(App.listDocuments()):
            App.closeDocument(name)
        publish(root, value=value)
        window.close()

    later(run, 800)
