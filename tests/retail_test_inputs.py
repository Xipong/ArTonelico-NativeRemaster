"""Resolve opt-in retail fixture paths without searching developer workspaces."""
import os
from pathlib import Path


def private_path(relative: str, *variables: str) -> Path | None:
    """Use a named input or an explicitly configured private bundle.

    Availability and source authentication belong to the consuming test. An
    absent configuration stays absent, so public test collection can still run.
    """
    for variable in variables:
        value = os.environ.get(variable)
        if value:
            return Path(value).expanduser()
    root = os.environ.get('AT1_PRIVATE_ROOT')
    return Path(root).expanduser() / relative if root else None
