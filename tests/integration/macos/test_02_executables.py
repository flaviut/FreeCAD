# SPDX-License-Identifier: LGPL-2.1-or-later

import os
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

import pytest

from mac import isolated_command, output


def test_gmsh(fc, tmp_path):
    # Mesh a solid with Gmsh and check for volume elements.
    assert fc.run(tmp_path, "engineering.gmsh") > 0


def test_netgen(fc, tmp_path):
    assert fc.run(tmp_path, "engineering.netgen") > 0


def test_calculix(fc, tmp_path):
    # Solve a loaded solid with CalculiX and inspect the displacement results.
    assert fc.run(tmp_path, "engineering.solve") > 0


def test_dot(fc, tmp_path):
    # Render a dependency graph without rearranging its nodes.
    assert fc.run(tmp_path, "engineering.graph") > 0


@pytest.mark.headless
def test_unflatten(fc):
    result = subprocess.check_output(
        [fc.home / "bin/unflatten", "-l", "2"], input=b"digraph {a -> {b c d}}", timeout=10
    )
    assert b"minlen" in result


def test_python(fc, tmp_path):
    # Start a child Python interpreter and import bundled packages.
    assert fc.run(tmp_path, "core.python") == "6"


@pytest.mark.headless
def test_resource_compiler(fc, tmp_path):
    # Compile a Qt resource without relying on the packager's Python installation.
    tool = fc.home / "bin/pyside6-rcc"
    (tmp_path / "hello.txt").write_text("hello")
    (tmp_path / "test.qrc").write_text("<RCC><qresource><file>hello.txt</file></qresource></RCC>")
    prefix = isolated_command() if os.getenv("FREECAD_BUILD_ROOT") else []
    env = {"PATH": f"{fc.home}/bin:/usr/bin:/bin", "PYTHONDONTWRITEBYTECODE": "1"}
    subprocess.run(
        [*prefix, tool, "test.qrc", "-o", "out.py"],
        cwd=tmp_path,
        check=True,
        env=env,
        timeout=20,
    )
    read_resource = """
import out
from PySide6.QtCore import QFile
resource = QFile(":/hello.txt")
assert resource.open(QFile.ReadOnly)
print(bytes(resource.readAll()).decode())
"""
    python = fc.home / "bin/python"
    assert output(*prefix, python, "-c", read_resource, cwd=tmp_path, env=env) == "hello"


@pytest.mark.headless
def test_command_line_script(fc, tmp_path):
    # Run a Python file headlessly and check the model it produces.
    script = tmp_path / "make.py"
    script.write_text("""import FreeCAD, Part
Part.makeBox(1, 2, 3).exportBrep('box.brep')
print('GUI=%d Volume=%g' % (FreeCAD.GuiUp, Part.read('box.brep').Volume))
""")
    output = fc.console(tmp_path, "--console", f"exec(open({str(script)!r}).read())")
    assert "GUI=0 Volume=6" in output.splitlines()


def test_graph_refresh_and_export(fc, tmp_path):
    # Export the open graph after adding a cylinder with layout adjustment enabled.
    fc.run(tmp_path, "engineering.graph", "export")
    labels = "".join(ET.parse(tmp_path / "graph.svg").getroot().itertext())
    assert "Box" in labels and "Cylinder" in labels

    data = (tmp_path / "graph.pdf").read_bytes()
    assert data.startswith(b"%PDF") and data.rstrip().endswith(b"%%EOF")


def test_bundled_tools(fc, tmp_path):
    # Check that FreeCAD chooses its own helpers over external installations.
    for tool, path in fc.run(tmp_path, "core.tools").items():
        assert path and Path(path).samefile(fc.home / "bin" / tool), (tool, path)
