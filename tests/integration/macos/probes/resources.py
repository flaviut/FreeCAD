# SPDX-License-Identifier: LGPL-2.1-or-later

from pathlib import Path

from PySide6.QtWidgets import QComboBox, QDialogButtonBox

from core import box
from driver import App, Gui, app, later, until, window


def roundtrip(root, kind):
    import Mesh
    import Part
    import importSVG

    doc = box()
    path = str(root / f"model.{kind}")
    exporter = {"step": Part, "stl": Mesh, "svg": importSVG}[kind]
    shape = doc.Box
    if kind == "svg":
        shape = doc.addObject("Part::Feature", "Outline")
        shape.Shape = Part.makeCircle(10)
        doc.recompute()
        Gui.activeDocument().activeView().viewTop()
    exporter.export([shape], path)
    App.closeDocument(doc.Name)
    imported = App.newDocument("Imported")
    exporter.insert(path, imported.Name)
    imported.recompute()
    if kind == "stl":
        return sum(o.Mesh.CountFacets for o in imported.Objects if hasattr(o, "Mesh"))
    shapes = [o.Shape for o in imported.Objects if hasattr(o, "Shape") and not o.Shape.isNull()]
    assert shapes and all(s.isValid() for s in shapes)
    return sum(s.Volume if kind == "step" else s.Length for s in shapes)


def drawing(root):
    import TechDrawGui

    doc = App.newDocument()
    page = doc.addObject("TechDraw::DrawPage", "Page")
    template = doc.addObject("TechDraw::DrawSVGTemplate", "Template")
    templates = Path(App.getResourceDir()) / "Mod/TechDraw/Templates/Blank/A4"
    template.Template = str(next(templates.rglob("*.svg")))
    page.Template = template
    annotation = doc.addObject("TechDraw::DrawViewAnnotation", "Text")
    annotation.Text = ["Acceptance drawing"]
    page.addView(annotation)
    doc.recompute()
    Gui.activeDocument().getObject(page.Name).doubleClicked()
    Gui.updateGui()
    TechDrawGui.exportPageAsSvg(page, str(root / "drawing.svg"))
    return template.Width.Value * template.Height.Value


def language(root):
    menu = window.menuBar().actions()[0]
    before = menu.text()
    Gui.setLocale("German")
    until(lambda: menu.text() != before)
    return menu.text().replace("&", "")


def theme(root):
    def appearance():
        return (app.styleSheet(), window.palette().window().color().name())

    def switch():
        dialog = app.activeModalWidget()
        combo = dialog.findChild(QComboBox, "themesCombobox")
        target = "FreeCAD Light" if combo.currentText() == "FreeCAD Dark" else "FreeCAD Dark"
        index = combo.findText(target)
        assert index >= 0
        combo.setCurrentIndex(index)
        combo.activated.emit(index)
        dialog.findChild(QDialogButtonBox, "buttonBox").button(QDialogButtonBox.Ok).click()

    before = appearance()
    later(switch)
    Gui.showPreferences("General", 0)
    until(lambda: before != appearance())
    return True


def shape_string(root):
    import Draft

    doc = App.newDocument()
    shape = Draft.make_shapestring("FreeCAD", "/System/Library/Fonts/Supplemental/Arial.ttf", 10)
    doc.recompute()
    return len(shape.Shape.Faces)
