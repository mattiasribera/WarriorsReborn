"""Next-gen material maps (region masks, detail normal, roughness / specular) for one character skin,
built from the player's own files. See cli.py."""
import os
import sys

_TOOLS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if _TOOLS not in sys.path:   # the sibling tools (model_extract, mesh_pack, texture_upscale, ...)
    sys.path.insert(0, _TOOLS)
