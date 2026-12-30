"""Control transfers shared by the Xbox passes over generated C."""
import re

# Labels start a line, optionally followed by a statement (e.g. R0_e: ;).
# A single instruction or native exit stub can jump to several destinations.
IDENT = r"[A-Za-z_][A-Za-z_0-9]*"
LABEL = re.compile(rf"^[ \t]*(?!case\b|default\b)({IDENT})[ \t]*:", re.M)
GOTO = re.compile(rf"\bgoto\s+({IDENT})\s*;")
