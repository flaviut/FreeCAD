---
name: freecad-issue-reproduction
description: Reproduce FreeCAD issues and check fixes using the simplest method that exercises the reported behavior. Includes a separate workflow for macro-based reproductions.
---

# Reproduce a FreeCAD issue

Test the reported behavior; do not fix production code unless asked.

## 1. Establish the case

Read the issue and comments with `gh issue view <number> --repo FreeCAD/FreeCAD --comments`. Inspect attachments and existing local reproductions. Preserve supplied files; use temporary copies.

Identify the failing operation and expected result. A similar model is a control, not a replacement for the reported case.

## 2. Choose the smallest reproducer

Reuse the supplied reproducer if it exercises the bug. Otherwise use the simplest check that does: a scratch script, an existing test, or direct GUI steps on an isolated display. Geometry and document behavior usually need only a headless check. An issue number, runtime check, GUI bug, or screenshot request does not by itself require an `FCMacro`.

Check the reported operation against an independent expectation. Shape validity alone does not prove correctness. For property-triggered bugs, check the original, changed, and restored states. Report the verdict, tested versions, and decisive check. If execution is blocked, report the blocker instead of a verdict. A local pass does not establish an upstream fix.

## Macro workflow (only when needed)

Use this workflow when the user asks for a macro, supplies one to run, or the reproduction needs FreeCAD's macro runner. Keep macro deliverables under `freecad-<number>/`.

### Create the macro if needed

Write `issue-<number>.FCMacro` that runs in ordinary FreeCAD without the repository, network, or external files. Generate geometry or embed the attachment as base64 and extract it temporarily.

Exercise the reported FreeCAD feature and recompute it; do not substitute a workaround or cached shape. Assert feature status as well as the defining behavior.

Leave the tested model visible with an informative camera and zoom. Raise on failure; leave screenshot capture and shutdown to `fc-macro`. Optional exports may use `FC_MACRO_OUTPUT`, but the macro must also run without it.

### Run the macro

Use `fc-macro` from the repository root. It builds the full selected variant, supplies Python dependencies, isolates preferences, and captures FreeCAD under Xvfb. Do not patch module paths or launch on the user's desktop.

For a cross-version check, as with issue 5824:

```bash
issue=5824
failed=0
for variant in occt-7_9 occt-8_0 occt-8_1; do
  nix develop ".#$variant" --command \
    fc-macro "$PWD/freecad-$issue/issue-$issue.FCMacro" \
    "$PWD/freecad-$issue/$variant" || failed=1
done
test "$failed" -eq 0
```

Inspect each `result.json` and `freecad.log`. Harness success proves only that the macro completed; its assertions must establish correctness. Record the source revision and actual FreeCAD/OCCT versions. Increase `FREECAD_MACRO_TIMEOUT` only if the operation needs more than 120 seconds.

If a check fails, distinguish a reproduction failure from a harness error before drawing a conclusion.

### Verify requested artifacts

Inspect any screenshot you deliver: the intended model should be visible, without dialogs or obscuring panels. Use geometry assertions for invisible defects such as filled cavities. Label screenshots of broken behavior as failure reproductions.

If a ZIP is requested, create `issue-<number>-macro.zip` containing only the self-contained macro. Extract it into a fresh directory and rerun it to check independence from working files. Include artifact paths in the report.

When evaluating changes to this skill, use [the evaluation cases](evaluations.md).
