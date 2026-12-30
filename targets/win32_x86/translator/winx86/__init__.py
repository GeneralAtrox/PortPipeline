"""winx86: Win32 (32-bit x86 PE) machine code to C. Design: docs/WIN32_X86_TARGET.md.
The decoder, lifter, walk and jump tables are the shared x86 core's modules (targets/x86_core/translator/x86core), found
through this package's path; what only Win32 has (the PE reader, import slots, exception blocks) is here."""
import pathlib
import runpy

runpy.run_path(str(pathlib.Path(__file__).resolve().parents[3] / "x86_core" / "forward.py"))["attach"](__path__)
