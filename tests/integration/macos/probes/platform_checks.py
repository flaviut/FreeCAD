# SPDX-License-Identifier: LGPL-2.1-or-later

import os
from pathlib import Path
import subprocess

from driver import until
from identity import objc, send, snapshot, text


def side_by_side(root, other):
    # The second launch runs the same small probe with its own isolated profile.
    child = root / "stable"
    child.mkdir()
    program = child / "check.py"
    program.write_text(f"""import os
from pathlib import Path
from PySide import QtCore
import FreeCADGui as Gui

def record():
    Path({str(child / 'pid')!r}).write_text(str(os.getpid()))
    QtCore.QTimer.singleShot(5000, Gui.getMainWindow().close)
QtCore.QTimer.singleShot(800, record)
""")
    subprocess.run(
        [
            "open",
            "-n",
            other,
            "--env",
            f"FREECAD_USER_HOME={child}",
            "--env",
            f"FREECAD_USER_DATA={child}",
            "--env",
            f"FREECAD_USER_TEMP={child}",
            "--args",
            str(program),
        ],
        check=True,
    )
    until((child / "pid").exists, timeout=30)
    pid = int((child / "pid").read_text())
    assert pid != os.getpid()
    stable = send(
        objc.objc_getClass(b"NSRunningApplication"), "runningApplicationWithProcessIdentifier:", pid
    )
    assert stable and Path(text(send(send(stable, "bundleURL"), "path"))).samefile(other)
    result = snapshot(root)
    result["stable_id"] = text(send(stable, "bundleIdentifier"))
    return result
