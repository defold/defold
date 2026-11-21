"""Extract the fixed IBL shader interface from shaderc's generated argument buffer."""
import re
import sys
from pathlib import Path

source, output, symbol = sys.argv[1:]
text = Path(source).read_text()
blocks = re.findall(r'struct spvDescriptorSetBuffer(\d+)\s*\{(.*?)\};', text, re.S)
bindings = []
for descriptor_set, block in blocks:
    if descriptor_set != '0':
        raise ValueError('IBL programs only support descriptor set zero')
    for declaration, index in re.findall(r'([^;]+)\[\[id\((\d+)\)\]\];', block):
        # Uniform blocks use their type name; image and sampler bindings use the variable name.
        uniform = re.fullmatch(r'\s*constant\s+(\w+)\s*\*\s*\w+\s*', declaration)
        resource = re.fullmatch(r'\s*(?:texture\w+<[^>]+>|sampler)\s+(\w+)\s*', declaration)
        if not uniform and not resource:
            raise ValueError(f'Unexpected IBL MSL resource: {declaration}')
        bindings.append(((uniform or resource).group(1), int(index)))
lines = ['// Generated from compiled MSL; do not edit.', '#include "iblc_program.h"',
         f'static const dmIblc::ProgramMapping {symbol}[] = {{']
lines += [f'    {{ "{name}", {index} }},' for name, index in bindings]
# A sentinel allows stages without any resources without using a zero-length C++ array.
lines += ['    { 0, 0 }', '};', '']
Path(output).write_text('\n'.join(lines))
