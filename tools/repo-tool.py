#!/usr/bin/env python3
"""Small wrapper kept for the old `tools/repo-tool.py test` command.
All work is done by build.py in the repository root."""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.exit(subprocess.call([sys.executable, os.path.join(HERE, "build.py")] + sys.argv[1:]))
