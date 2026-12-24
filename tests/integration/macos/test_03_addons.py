# SPDX-License-Identifier: LGPL-2.1-or-later

import os
import subprocess


def test_refresh_catalog(fc, tmp_path):
    fc.run(tmp_path, "addons.catalog")


def test_workbench_lifecycle(fc, tmp_path):
    # Each launch uses the same profile. The update adds a Python dependency.
    fc.run(tmp_path, "addons.install")
    assert fc.run(tmp_path, "addons.use_and_update") == "Model_one"
    assert fc.run(tmp_path, "addons.use_and_uninstall") == "Model_42"
    fc.run(tmp_path, "addons.check_removed")


def test_install_macro(fc, tmp_path):
    # Install a macro and run it from the user's macro directory.
    assert fc.run(tmp_path, "addons.macro") == "InstalledMacro"


def test_custom_repository(fc, tmp_path):
    url = os.getenv("FREECAD_TEST_REPOSITORY")
    if url:
        assert url.startswith("https://")
        fc.run(tmp_path, "addons.custom", url, os.getenv("FREECAD_TEST_BRANCH", "main"))
        return

    # Only the requested branch contains the addon.
    repo = tmp_path / "repository"
    repo.mkdir()

    def git(*args):
        subprocess.run(
            [
                "git",
                "-c",
                "user.name=FreeCAD",
                "-c",
                "user.email=test@example.invalid",
                "-c",
                "commit.gpgsign=false",
                *args,
            ],
            cwd=repo,
            check=True,
            timeout=15,
        )

    git("init", "-b", "main")
    git("commit", "--allow-empty", "-m", "Initialize repository")
    git("checkout", "-b", "addon")
    (repo / "InitGui.py").write_text("# AcceptanceWorkbench\n")
    git("add", "InitGui.py")
    git("commit", "-m", "Add workbench")
    git("checkout", "main")
    fc.run(tmp_path, "addons.custom", str(repo), "addon")
