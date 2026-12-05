# CyBryd - examples/python/automation.py
# An editor automation script (run by PythonEditorExample.cpp under the Editor profile): imports the files an
# artist exported, applies the project's naming and tagging rules, writes a report with the standard library and
# starts a build.
#
# Copyright (c) 2026 MrMybal CyberAlien - MIT License
"""Imports a folder of exported assets, post-processes each one, then builds."""

import json
import pathlib
import re

import cyngine

KINDS = {".fbx": "mesh", ".png": "texture", ".wav": "sound"}
VALID_NAME = re.compile(r"[a-z0-9_]+")


def clean_name(stem):
    """The project's naming rule: lowercase, digits and underscores."""
    return re.sub(r"[^a-z0-9_]+", "_", stem.lower()).strip("_")


# What the editor's session collected, for the report.
_session = {"signals": [], "renamed": [], "skipped": []}


def run(db, folder):
    """Imports every asset of `folder` into `db` (an AssetDatabase). Returns the number of assets imported."""
    _session.update(signals=[], renamed=[], skipped=[])
    db.imported.connect(_session["signals"].append)  # the database reports each import
    before = db.count()
    for file in sorted(pathlib.Path(folder).iterdir()):
        kind = KINDS.get(file.suffix.lower())
        if kind is None:
            _session["skipped"].append(file.name)
            continue
        db.importAsset(path=file.as_posix(), kind=kind)
    return db.count() - before


def postprocess(asset):
    """Called by the editor for each imported Asset: applies the project's sizing, tagging and naming rules."""
    file = pathlib.Path(asset.path)
    asset.sizeKb = max(1, file.stat().st_size // 1024)
    asset.tag = "ui" if "icon" in file.stem.lower() else "world"
    if asset.kind == "mesh":
        asset.pivot = cyngine.Vec3(0, 0.5, 0)  # meshes stand on the ground
    if not VALID_NAME.fullmatch(file.stem):
        asset.rename(clean_name(file.stem) + file.suffix.lower())
        _session["renamed"].append(asset.path.rsplit("/", 1)[-1])


def finish(db):
    """Builds, then returns the session's JSON report."""
    built = cyngine.Build.run("win64")
    report = {
        "profile": cyngine.profile(),
        "imported": db.count(),
        "signals": len(_session["signals"]),
        "renamed": _session["renamed"],
        "skipped": _session["skipped"],
        "built": built,
    }
    return json.dumps(report, sort_keys=True)


if __name__ == "__main__":
    print("Run by the CyBryd editor: cybryd_example_python")
