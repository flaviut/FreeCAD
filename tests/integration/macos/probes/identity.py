# SPDX-License-Identifier: LGPL-2.1-or-later

import ctypes as c
import hashlib
import os
import subprocess

from PySide6.QtCore import Qt
from PySide6.QtGui import QImage
from PySide6.QtWidgets import QLabel

from driver import App, Gui, app, later, until

# Inspect the native menu, not the Qt actions from which macOS builds it.
objc = c.CDLL("/usr/lib/libobjc.A.dylib")
objc.objc_getClass.restype = objc.sel_registerName.restype = c.c_void_p


def send(obj, selector, *args, result=c.c_void_p):
    signature = c.CFUNCTYPE(result, c.c_void_p, c.c_void_p, *([c.c_long] * len(args)))
    method = signature(("objc_msgSend", objc))
    return method(obj, objc.sel_registerName(selector.encode()), *args)


def text(obj):
    return (send(obj, "UTF8String", result=c.c_char_p) or b"").decode()


def icon_pixels(current):
    # TIFF metadata can change on restart without changing the displayed icon.
    image = send(send(current, "icon"), "TIFFRepresentation")
    if not image:
        return None
    data = c.string_at(send(image, "bytes"), send(image, "length", result=c.c_ulong))
    icon = QImage.fromData(data)
    if icon.isNull():
        return None
    scaled = icon.scaled(64, 64, Qt.IgnoreAspectRatio, Qt.SmoothTransformation)
    rgba = scaled.convertToFormat(QImage.Format_RGBA8888)
    return hashlib.sha256(rgba.constBits()).hexdigest()


def snapshot(root):
    current = send(objc.objc_getClass(b"NSRunningApplication"), "currentApplication")
    application = send(objc.objc_getClass(b"NSApplication"), "sharedApplication")
    # The parent item can say “Apple”; its submenu carries the displayed app name.
    first = send(send(application, "mainMenu"), "itemAtIndex:", 0)
    menu = send(first, "submenu")
    titles = [
        text(send(send(menu, "itemAtIndex:", i), "title"))
        for i in range(send(menu, "numberOfItems", result=c.c_long))
    ]
    log = (root / "fc.log").read_text(errors="replace")
    # LaunchServices keeps a record of an exited parent while its child runs.
    entries = subprocess.check_output(["lsappinfo", "list"], text=True).splitlines()
    live = sum(
        line.strip() == f'executable path="{app.applicationFilePath()}"'
        and "exited-with-subordinates" not in details
        for line, details in zip(entries, entries[1:])
    )
    return dict(
        pid=os.getpid(),
        exe=app.applicationFilePath(),
        menu=text(send(menu, "title")),
        instances=live,
        items=titles,
        id=text(send(current, "bundleIdentifier")),
        name=text(send(current, "localizedName")),
        dock=icon_pixels(current),
        profile=App.getUserAppDataDir(),
        safe=App.ConfigGet("SafeMode"),
        nav="Enabling 3Dconnexion Navigation Framework" in log
        and "Navigation Framework disabled" not in log,
    )


def about(root):
    result = {}

    def inspect():
        dialog = app.activeModalWidget()
        assert dialog is not None
        result["name"] = dialog.findChild(QLabel, "labelAuthor").text()
        result["version"] = dialog.findChild(QLabel, "labelBuildVersion").text()
        result["expected"] = ".".join(App.Version()[:3])
        dialog.close()

    later(inspect)
    Gui.runCommand("Std_About")
    until(lambda: result)
    return result
