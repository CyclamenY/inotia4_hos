"""Allow `python -m tools.deploy ...` to invoke deploy_app."""

from __future__ import annotations

from tools.deploy.deploy_app import main

if __name__ == "__main__":
    raise SystemExit(main())
