"""Build a private Ghidra language module from the operator's installed SLEIGH sources."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "translator/out"
MODULE = OUT / "N64"
ID = "MIPS:BE:64:n64_fr0"


def config():
    local = ROOT.parents[1] / "config.local.json"
    return json.loads(local.read_text()) if local.exists() else {}


def settings():
    cfg = config()
    return (Path(os.getenv("GHIDRA_HOME") or cfg["ghidra_home"]),
            Path(os.getenv("JAVA_HOME_21") or cfg["java_home"]))


def install(home, java, module=MODULE):
    original = home / "Ghidra/Processors/MIPS/data/languages"
    dest = module / "data/languages"
    dest.mkdir(parents=True, exist_ok=True)
    (module / "Module.manifest").touch()
    for src in original.glob("*.sinc"):
        text = src.read_text()
        if src.name == "mips.sinc":
            assert text.count('@define FREGSIZE "8"') == 2
            text = text.replace('@define FREGSIZE "8"', '@define FREGSIZE "4"')
        if src.name == "mips64Instructions.sinc":
            for mnemonic, old, new in (("dmfc1", "RT = fs;", "RT = fsD;"),
                                       ("dmtc1", "fs = RTsrc;", "fsD = RTsrc;")):
                start = text.index(":" + mnemonic + " ")
                end = text.index("}", start)
                body = text[start:end]
                assert old in body
                text = text[:start] + body.replace("{", "& fsD {").replace(old, new) + text[end:]
        (dest / src.name).write_text(text)
    shutil.copyfile(original / "mips64be.slaspec", dest / "n64.slaspec")
    shutil.copyfile(original / "mips64.pspec", dest / "mips64.pspec")
    lang = ET.parse(original / "mips.ldefs").find(".//language[@id='MIPS:BE:64:64-32addr']")
    lang.attrib.update(id=ID, variant="n64_fr0", slafile="n64.sla")
    lang.attrib.pop("manualindexfile", None)
    lang.find("description").text = "VR4300 big endian, 32-bit address, paired FPRs"
    for child in list(lang):
        if child.tag == "compiler" and child.get("id") in ("default", "o32", "n32"):
            abi = "n32" if child.get("id") == "n32" else "o32"
            spec = f"mips64_32_{abi}.cspec"
            child.set("spec", spec)
            abi_spec = ET.parse(original / spec)
            for entry in abi_spec.findall(".//pentry[@metatype='float']"):
                reg = entry.find("register")
                if reg is None:
                    continue
                num = int(reg.get("name")[1:])
                if num % 2:
                    entry.set("maxsize","4")
                else:
                    reg.set("name", f"f{num}_{num+1}")
            abi_spec.write(dest / spec)
        elif child.tag not in ("description", "truncate_space"):
            lang.remove(child)
    defs = ET.Element("language_definitions")
    defs.append(lang)
    ET.ElementTree(defs).write(dest / "n64.ldefs")
    subprocess.run([home / "support/sleigh.bat", dest / "n64.slaspec"], check=True,
                   env=dict(os.environ, JAVA_HOME=str(java)), cwd=dest)


def run(*args):
    home, java = settings()
    if not (MODULE / "data/languages/n64.sla").is_file():
        install(home, java)
    jars = sorted((home / "Ghidra").glob("**/lib/*.jar"))
    sources = [*sorted((ROOT / "ghidra_scripts").glob("*.java")), ROOT / "template/TcInputs.java",
               ROOT / "ghidra_lang/N64Headless.java"]
    opts = OUT / "classpath.args"
    opts.write_text('-classpath "' + ";".join(p.as_posix() for p in [OUT, *jars]) + '"')
    subprocess.run([java / "bin/javac", "-proc:none", "@" + str(opts), "-d", OUT, *sources], check=True)
    subprocess.run([java / "bin/java", "@" + str(opts), "-Djava.awt.headless=true",
                    "N64Headless", home, MODULE, *args], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--module", type=Path, default=MODULE)
    install(*settings(), parser.parse_args().module.resolve())
