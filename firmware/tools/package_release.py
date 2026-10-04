#!/usr/bin/env python3
"""Compatibility entry point; use package_preview.py for explicit build/SDK/output paths."""
import os
from pathlib import Path

from package_preview import package

firmware = Path(__file__).resolve().parents[1]
archive = package(firmware / 'build', Path(os.environ['IDF_PATH']), firmware / 'build/preview')
print(f'Generic preview: {archive}')
