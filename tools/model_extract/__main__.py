"""Entry point: `python3 tools/model_extract ...` or `python3 -m model_extract` from tools/."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from model_extract.cli import main  # noqa: E402

sys.exit(main())
