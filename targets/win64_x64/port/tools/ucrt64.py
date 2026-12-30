"""Explicit UCRT API sets. Existing core imports keep their original bindings."""
from pathlib import Path
import re

UCRT = set()
for line in (Path(__file__).parents[1]/'runtime/ucrt/api.inc').read_text().splitlines():
    if line.startswith('/*'):
        continue
    family, symbol, _service = re.fullmatch(r'UC\((\w+), (\w+), (\w+)\)', line).groups()
    if family != 'ucrtbase':
        UCRT.add((f'api-ms-win-crt-{family}-l1-1-0', symbol))
    UCRT.add(('ucrtbase', symbol))
