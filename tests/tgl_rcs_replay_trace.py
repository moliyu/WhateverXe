#!/usr/bin/env python3
"""Exercise the production reset/replay observer with native call boundaries modeled."""
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='wex-rcs-replay-') as directory:
    binary = Path(directory) / 'trace-test'
    subprocess.run([
        'clang++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
        '-fno-omit-frame-pointer', '-I' + str(root / 'WhateverXe'),
        str(root / 'tests/tgl_rcs_replay_trace_fixture.cpp'), '-o', str(binary),
    ], check=True)
    subprocess.run([str(binary), *sys.argv[1:]], check=True)
