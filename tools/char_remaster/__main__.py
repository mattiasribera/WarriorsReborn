"""python3 -m char_remaster (from tools/, or `python3 tools/char_remaster`)."""
import os
import sys

if __package__ in (None, ""):   # run as a directory: put tools/ on the path and import the package
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from char_remaster.cli import main
else:
    from .cli import main

sys.exit(main())
