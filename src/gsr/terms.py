"""First-run terms and the ethical/legal guardrails for recovery work.

GameSourceRecover is a preservation, modding and interoperability tool. It is
not a DRM-circumvention or piracy tool. Recovery is only lawful and ethical
when you own the build or are authorised to analyse it.
"""
from __future__ import annotations

import json
import os
import sys
from pathlib import Path

TERMS = """\
GAMESOURCERECOVER - TERMS OF USE

This tool recovers readable code, metadata and assets from a game BUILD.
It does NOT contain any game, crack, key, or DRM bypass, and it cannot
recover a source project that was never shipped in the build.

By using it you agree that you will only run it against a build that you
own, have been authorised to analyse, or that is distributed in a form that
permits this kind of analysis. You will:

  * use recovered material for learning, modding, accessibility, bug fixes,
    preservation or interoperability;
  * respect the original licence and NOT redistribute proprietary code,
    assets or recovered source as your own work;
  * not use it to cheat in online multiplayer games or to bypass anti-cheat,
    DRM, license checks or access controls;
  * not use recovered code to build malware, cheats for sale, or to infringe
    the rights of the original authors.

A decompilation is a reconstruction. It is rarely byte-identical to the
original source and may contain errors. Treat it as a reference, not as the
original project.

If you do not agree, press Ctrl+C / quit now and delete this program.
"""

CONFIG_DIR = Path(os.environ.get("GSR_CONFIG_DIR",
                                 str(Path.home() / ".gamesourcerrecover")))
CONFIG_FILE = CONFIG_DIR / "config.json"


def _load() -> dict:
    try:
        return json.loads(CONFIG_FILE.read_text(encoding="utf-8"))
    except Exception:
        return {}


def _save(cfg: dict) -> None:
    try:
        CONFIG_DIR.mkdir(parents=True, exist_ok=True)
        CONFIG_FILE.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
    except OSError:
        pass


def has_accepted() -> bool:
    return bool(_load().get("terms_accepted"))


def accept() -> None:
    cfg = _load()
    cfg["terms_accepted"] = True
    _save(cfg)


def reset_acceptance() -> None:
    cfg = _load()
    cfg.pop("terms_accepted", None)
    _save(cfg)


def require_accepted(auto_accept: bool = False) -> bool:
    """Print terms and require acceptance. Returns True if accepted.

    *auto_accept* is used by CI / non-interactive packaging checks.
    """
    if has_accepted():
        return True
    if auto_accept:
        accept()
        return True
    print(TERMS)
    print("-" * 72)
    try:
        ans = input("Do you accept these terms? [y/N] ").strip().lower()
    except EOFError:
        ans = ""
    if ans in ("y", "yes"):
        accept()
        print("Terms accepted. Configuration saved to", CONFIG_FILE)
        return True
    print("Not accepted. Exiting.")
    return False


if __name__ == "__main__":
    sys.exit(0 if require_accepted() else 1)
