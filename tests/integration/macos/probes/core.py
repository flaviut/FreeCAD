# SPDX-License-Identifier: LGPL-2.1-or-later

import os
import shutil
import subprocess
import sys
from pathlib import Path

from driver import App, Gui, app, until, window


def startup(root):
    return dict(
        exe=app.applicationFilePath(),
        home=App.getHomePath(),
        name=app.applicationName(),
        pid=os.getpid(),
        title=window.windowTitle(),
        prefix=os.getenv("PREFIX"),
        cert=os.getenv("SSL_CERT_FILE"),
        pythonhome=os.getenv("PYTHONHOME"),
    )


def box():
    doc = App.newDocument("Test")
    doc.addObject("Part::Box", "Box")
    doc.recompute()
    assert doc.Box.Shape.Volume > 0
    return doc


def model(root):
    import importlib

    for name in ("Part", "Mesh", "Fem", "pivy.coin", "PySide6", "numpy"):
        importlib.import_module(name)

    Gui.activateWorkbench("PartWorkbench")
    assert Gui.activeWorkbench().name() == "PartWorkbench"
    doc = box()
    return dict(
        startup(root),
        workbench=Gui.activeWorkbench().name(),
        volume=doc.Box.Shape.Volume,
    )


def tools(root):
    return {
        name: shutil.which(name)
        for name in ("ccx", "gmsh", "dot", "unflatten", "python", "pip", "pyside6-rcc")
    }


def python(root):
    return subprocess.check_output(
        [sys.executable, "-B", "-c", "import numpy, PySide6; print(numpy.arange(4).sum())"],
        text=True,
        timeout=30,
    ).strip()


def examples(root, *paths):
    for path in paths:
        doc = App.openDocument(path)
        assert doc.Objects and Gui.activeDocument().Document == doc, path
        App.closeDocument(doc.Name)


def reopen(root):
    doc = box()
    doc.Box.Length = 42
    doc.recompute()
    path = str(root / "Saved model.FCStd")
    doc.saveAs(path)
    App.closeDocument(doc.Name)
    return App.openDocument(path).Box.Shape.Volume


def workbenches(root):
    from PySide6.QtGui import QAction

    # BIM's first-run welcome dialog blocks workbench switching.
    App.ParamGet("User parameter:BaseApp/Preferences/Mod/BIM").SetBool("FirstTime", False)

    tools = {
        "AssemblyWorkbench": "Assembly_CreateAssembly",
        "BIMWorkbench": "Arch_Wall",
        "CAMWorkbench": "CAM_Job",
        "DraftWorkbench": "Draft_Line",
        "FemWorkbench": "FEM_Analysis",
        "InspectionWorkbench": "Inspection_VisualInspection",
        "MaterialWorkbench": "Material_Edit",
        "MeshWorkbench": "Mesh_Import",
        "OpenSCADWorkbench": "OpenSCAD_AddOpenSCADElement",
        "PartWorkbench": "Part_Box",
        "PartDesignWorkbench": "PartDesign_Body",
        "PointsWorkbench": "Points_Import",
        "ReverseEngineeringWorkbench": "Reen_ApproxPlane",
        "RobotWorkbench": "Robot_InsertWaypoint",
        "SketcherWorkbench": "Sketcher_NewSketch",
        "SpreadsheetWorkbench": "Spreadsheet_CreateSheet",
        "SurfaceWorkbench": "Surface_Filling",
        "TechDrawWorkbench": "TechDraw_PageDefault",
        "TestWorkbench": "Test_Test",
    }
    available = set(Gui.listWorkbenches()) - {"NoneWorkbench"}
    missing = tools.keys() - available
    assert not missing, f"Missing workbenches: {sorted(missing)}"

    for name in sorted(available):
        App.Console.PrintLog(f"Activating {name}\n")
        Gui.activateWorkbench(name)
        app.processEvents()
        action = window.findChild(QAction, name)
        if action is not None and action.isVisible():
            assert not action.icon().isNull(), f"Missing icon: {name}"
        assert Gui.activeWorkbench().name() == name, name
        if name in tools:
            assert tools[name] in Gui.listCommands(), f"{name} did not load {tools[name]}"


def desktop(root, path):
    window.raise_()
    window.activateWindow()
    until(window.isActiveWindow)
    (root / "ready").write_text(str(os.getpid()))
    until((root / "done").exists, timeout=25)
    if path:
        return finder(root, path, "drop")
    return startup(root)


def finder(root, path, mode):
    if mode == "running":
        subprocess.run(
            ["open", "-a", str(Path(app.applicationFilePath()).parents[2]), path], check=True
        )
    until(
        lambda: App.ActiveDocument
        and App.ActiveDocument.FileName
        and Path(App.ActiveDocument.FileName).samefile(path)
    )
    assert App.ActiveDocument.Objects, path
    return startup(root)
