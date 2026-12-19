"""Allow running `python -m tools.build`."""

from __future__ import annotations

import sys
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from tools.build.build_hap import main

if __name__ == "__main__":
    raise SystemExit(main())
