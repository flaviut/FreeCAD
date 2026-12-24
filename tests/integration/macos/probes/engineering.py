# SPDX-License-Identifier: LGPL-2.1-or-later

from PySide6.QtSvg import QSvgRenderer
from PySide6.QtWidgets import QFileDialog, QLineEdit

from core import box
from driver import App, Gui, app, later, until, window


def relocated(root):
    from core import model, python

    result = model(root)
    assert python(root) == "6"
    assert gmsh(root) > 0
    assert graph(root, "unflatten") > 0
    return result


def netgen(root):
    Gui.activateWorkbench("FemWorkbench")
    doc = box()
    Gui.Selection.addSelection(doc.Box)
    Gui.runCommand("FEM_MeshNetgenFromShape")
    mesh = doc.ActiveObject
    Gui.Control.activeTaskDialog().accept()
    return mesh.FemMesh.VolumeCount


def gmsh(root):
    import ObjectsFem
    from femmesh.gmshtools import GmshTools

    doc = box()
    mesh = ObjectsFem.makeMeshGmsh(doc)
    mesh.Shape = doc.Box
    doc.recompute()
    runner = GmshTools(mesh)
    assert runner.run(blocking=True)
    assert runner.process.exitCode() == 0 and mesh.FemMesh.VolumeCount, (
        bytes(runner.process.readAllStandardOutput()),
        bytes(runner.process.readAllStandardError()),
    )
    return mesh.FemMesh.VolumeCount


def solve(root):
    from femexamples.boxanalysis_static import setup
    from femtools.ccxtools import FemToolsCcx

    doc = setup()
    solver = FemToolsCcx(analysis=doc.Analysis)
    solver.update_objects()
    solver.setup_working_dir(str(root))
    assert not solver.check_prerequisites()
    solver.write_inp_file()
    assert solver.ccx_run() == 0
    solver.load_results()
    results = [obj for obj in doc.Objects if hasattr(obj, "DisplacementLengths")]
    return max(max(obj.DisplacementLengths) for obj in results)


def graph(root, mode="plain"):
    doc = box()
    prefs = "User parameter:BaseApp/Preferences/"
    App.ParamGet(prefs + "DependencyGraph").SetBool("Unflatten", mode != "plain")
    App.ParamGet(prefs + "Dialog").SetBool("DontUseNativeDialog", True)
    previous = window.findChildren(QSvgRenderer)
    Gui.runCommand("Std_DependencyGraph")
    renderer = until(
        lambda: next(
            (r for r in window.findChildren(QSvgRenderer) if r not in previous and r.isValid()),
            None,
        )
    )
    size = renderer.defaultSize()
    assert not size.isEmpty()
    if mode != "export":
        return size.width()

    doc.addObject("Part::Cylinder", "Cylinder")
    doc.recompute()
    until(lambda: renderer.defaultSize() != size)

    save_graph(root / "graph.svg")
    save_graph(root / "graph.pdf")


def save_graph(target):
    def select_file():
        dialog = app.activeModalWidget()
        assert isinstance(dialog, QFileDialog), dialog
        filters = dialog.nameFilters()
        selected = next((f for f in filters if "*" + target.suffix in f), None)
        assert selected, (dialog.windowTitle(), filters, target)
        dialog.selectNameFilter(selected)
        dialog.setDirectory(str(target.parent))
        dialog.findChild(QLineEdit, "fileNameEdit").setText(target.name)
        assert dialog.selectedFiles() == [str(target)], dialog.selectedFiles()
        dialog.accept()

    later(select_file)
    Gui.runCommand("Std_SaveAs")
    until(lambda: target.exists() and target.stat().st_size)
