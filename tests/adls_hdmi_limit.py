#!/usr/bin/env python3
"""Compile the production opt-in installer against a bounded patcher mock."""
from pathlib import Path
import re,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
source=(root/'WhateverXe/kern_xe.cpp').read_text()
function=re.search(r'void XE::processADLSHDMILimit\(.*?\n\}',source,re.S).group()
fixture=(root/'tests/adls_hdmi_limit_fixture.cpp').read_text().replace('// FUNCTION',function)
# Retain the installer in the ADL-S branch, after its native clock qualification.
assert 'setProperty("ADLSClockReady",ready);\n    processADLSHDMILimit(patcher,index,address,size);' in source
with tempfile.TemporaryDirectory(prefix='adls-hdmi-limit-') as d:
    d=Path(d);(d/'test.cpp').write_text(fixture)
    subprocess.run(['clang++','-std=c++17','-O1','-g','-fsanitize=address,undefined',
                    '-I'+str(root/'WhateverXe'),str(d/'test.cpp'),'-o',str(d/'test')],check=True)
    subprocess.run([str(d/'test')],check=True)
