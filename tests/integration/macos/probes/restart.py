# SPDX-License-Identifier: LGPL-2.1-or-later

import json
import os
from pathlib import Path

from PySide6.QtWidgets import QComboBox, QDialogButtonBox, QMessageBox, QPushButton

import addons
from core import box
from driver import App, Gui, RESTART, app, later, until, window
from engineering import graph
from identity import snapshot


def click(button, expected):
    dialog = app.activeModalWidget()
    assert isinstance(dialog, QMessageBox) and expected in dialog.text(), dialog
    dialog.button(button).click()


def preferences():
    def change():
        dialog = app.activeModalWidget()
        combo = dialog.findChild(QComboBox, "WorkbenchSelectorType")
        assert combo.isVisible()
        combo.setCurrentIndex(1 - combo.currentIndex())
        later(lambda: click(QMessageBox.Ok, "Restart"))
        dialog.findChild(QDialogButtonBox, "buttonBox").button(QDialogButtonBox.Ok).click()

    later(change)
    Gui.showPreferences("Workbenches", 0)


def exercise(root, action):
    state = root / "before.json"
    prefs = App.ParamGet("User parameter:BaseApp/Preferences/Acceptance")
    if state.exists():
        before = json.loads(state.read_text())
        after = snapshot(root)
        after["saved"] = prefs.GetString("marker")
        wb = App.ParamGet("User parameter:BaseApp/Preferences/Workbenches")
        after["selector"] = wb.GetInt("WorkbenchSelectorType", 0)
        after["addon"] = addons.NAME in Gui.listWorkbenches()
        after["graph"] = graph(root)
        return dict(before=before, after=after)

    prefs.SetString("marker", "restart")
    state.write_text(json.dumps(snapshot(root)))
    if action == "preferences":
        preferences()
    elif action == "addon":
        from addonmanager_utilities import restart_freecad

        addons.install(root)
        restart_freecad()
    elif action == "safe":
        later(lambda: click(QMessageBox.Yes, "Restart"))
        Gui.runCommand("Std_RestartInSafeMode")
    else:
        raise ValueError(action)
    return RESTART


def migrate(directory):
    root = Path(directory)
    launches = root / "launches"
    with launches.open("a") as log:
        print(os.getpid(), file=log)
    if len(launches.read_text().splitlines()) != 1:
        return

    def copy():
        dialog = app.activeModalWidget()
        if not dialog or not dialog.objectName().endswith("DlgVersionMigrator"):
            later(copy, 100)
            return
        assert Path(App.getUserAppDataDir()).resolve().is_relative_to(root)
        assert Path(App.ConfigGet("UserConfigPath")).resolve().is_relative_to(root)
        next(
            b for b in dialog.findChildren(QPushButton) if "Copy Configuration" in b.text()
        ).click()

    later(copy)


def migrated(root):
    version = "v{}-{}".format(*App.Version()[:2])
    assert Path(App.getUserAppDataDir()).name == version
    assert Path(App.ConfigGet("UserConfigPath")).name == version
    assert (
        App.ParamGet("User parameter:BaseApp/Preferences/Acceptance").GetString("marker")
        == "legacy"
    )
    return dict(
        snapshot(root),
        pids=list(map(int, (root / "launches").read_text().split())),
        graph=graph(root),
    )


def cancel(root):
    doc = box()
    cancelled = []

    def cancel_close():
        dialog = app.activeModalWidget()
        assert dialog is not None
        dialog.reject()
        cancelled.append(dialog.windowTitle())

    later(cancel_close, 2200)
    preferences()
    until(lambda: cancelled)
    assert window.isVisible() and doc.Name in App.listDocuments()
    doc.Box.Length = 23
    doc.recompute()
    return doc.Box.Shape.Volume
