# FreeCAD integration tests on macOS

Use a packaged FreeCAD app with `Contents/Resources/bin/freecadcmd` inside it.
The tests run `/Applications/FreeCAD.app` by default. To test your own changes,
rebuild the bundle and set its path before running pytest, for example:

```sh
export FREECAD_APP="$HOME/Applications/FreeCAD.app"
```

## First run

Start in the FreeCAD repository root on a Mac with Python 3.10 or newer and
the Xcode command line tools. Use a separate Python environment for pytest,
not the interpreter inside FreeCAD.

```sh
python3 -m venv ~/.venvs/freecad-macos
source ~/.venvs/freecad-macos/bin/activate
python -m pip install -r tests/integration/macos/requirements.txt
python -m pytest tests/integration/macos -m headless
```

The last command checks the packaged command-line tools, Python imports and
signatures without taking over the desktop. In a new terminal, repeat the
`source` command and any `export` commands you used.

## Run the desktop tests

Use an unlocked Mac with an English interface. Close other FreeCAD instances.
In **System Settings → Privacy & Security**, allow the terminal running pytest
to use **Accessibility** and **Screen Recording**. The tests move the pointer,
send keystrokes and capture parts of the screen. Leave the desktop idle until
pytest finishes. The addon catalog checks need internet access.

```sh
python -m pytest tests/integration/macos
```

This includes the headless checks. If you enabled `ENABLE_DEVELOPER_TESTS`
in a macOS GUI build, the `test_macos_integration` build target runs the same
suite with the active Python environment. Ordinary CTest runs leave it out.

Pytest lists failures and skip reasons at the end. A skip means a prerequisite
was missing or the check doesn't apply to this Mac. To rerun one test, use its
name from the summary. For example, to check workbench activation:

```sh
python -m pytest tests/integration/macos -k test_workbenches -v
```

For parallel runs, use `-n 2 --dist=loadgroup` so only one worker controls the
desktop. To include the interactive SpaceMouse check, run with `--manual -s`
without parallel workers.

## Test additional builds

Export only the variables relevant to your test, then rerun pytest. For
example, to test an executable from your build tree:

```sh
export FREECAD_DEV="$PWD/build/relWithDebInfo/bin/FreeCAD"
python -m pytest tests/integration/macos/test_08_layouts.py -k development
```

| Variable | What to supply |
| --- | --- |
| `FREECAD_BUILD_ROOT` | Original build tree to deny access to during relocation tests. |
| `FREECAD_BREW` | Homebrew's `freecad` executable symlink, not its resolved target. |
| `FREECAD_NATIVE_APP` | Non-Conda `.app` with libraries in `Contents/lib`. If unset, the tests can assemble one from `FREECAD_BREW`. |
| `FREECAD_STABLE_APP` | A separate stable `.app` to open alongside the candidate. |
| `FREECAD_APPLICATION_APP`, `FREECAD_EXENAME_APP` | Branded bundles with `Application` set or only `ExeName` set in `branding.xml`, respectively. |
| `FREECAD_TEST_REPOSITORY`, `FREECAD_TEST_BRANCH` | A trusted HTTPS addon repository and branch (default `main`) to use in place of the local Git fixture. |
