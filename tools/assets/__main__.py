"""Allow running `python -m tools.assets`."""

from .stage_rawfile import main

if __name__ == "__main__":
    raise SystemExit(main())
