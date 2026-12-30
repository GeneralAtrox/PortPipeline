"""xbx86: PortPipeline's own original-Xbox (x86-32, Pentium III) translator. Design: docs/XBOX_X86_TARGET.md.
The decoder, lifter, walk and jump tables are the shared x86 core's modules (targets/x86_core/translator/x86core), found
through this package's path; what only the Xbox has (XBE, kernel exports, linker map, import slots) is here."""
import pathlib
import runpy

runpy.run_path(str(pathlib.Path(__file__).resolve().parents[3] / "x86_core" / "forward.py"))["attach"](__path__)
