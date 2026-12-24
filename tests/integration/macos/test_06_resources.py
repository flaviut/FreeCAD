# SPDX-License-Identifier: LGPL-2.1-or-later

import math
import xml.etree.ElementTree as ET

import pytest


def test_step(fc, tmp_path):
    # Export a STEP solid and check the imported volume.
    assert fc.run(tmp_path, "resources.roundtrip", "step") == pytest.approx(1000)


def test_stl(fc, tmp_path):
    # Export an STL mesh and check the imported triangles.
    assert fc.run(tmp_path, "resources.roundtrip", "stl") == 12


def test_svg(fc, tmp_path):
    # Export a circle as SVG and check its imported circumference.
    assert fc.run(tmp_path, "resources.roundtrip", "svg") == pytest.approx(20 * math.pi, rel=0.01)


def test_techdraw_template(fc, tmp_path):
    assert fc.run(tmp_path, "resources.drawing") == pytest.approx(210 * 297)
    drawing = ET.parse(tmp_path / "drawing.svg").getroot()
    assert drawing.tag.endswith("svg")
    assert "Acceptance drawing" in "".join(drawing.itertext())


def test_examples(fc, tmp_path):
    # Open every example document shipped with FreeCAD.
    examples = sorted((fc.home / "share/examples").glob("*.FCStd"))
    assert examples
    fc.run(tmp_path, "core.examples", *map(str, examples))


def test_language(fc, tmp_path):
    # Switch to German and check that the File menu is translated.
    assert fc.run(tmp_path, "resources.language") == "Datei"


def test_theme(fc, tmp_path):
    # Apply a different theme and check that the window appearance changes.
    assert fc.run(tmp_path, "resources.theme")


def test_shape_string(fc, tmp_path):
    # Turn text into visible Draft geometry using a system font.
    assert fc.run(tmp_path, "resources.shape_string") >= 7
