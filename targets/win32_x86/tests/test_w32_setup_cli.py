"""Transactional setup, offline verification and the Base release checker."""
import hashlib
import itertools
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess

from test_w32_setup import invoke, launch_defaults, runners, setup, verify


def test_identical_rebuild_and_offline(runners, tmp_path):
    root, optical, reference, binaries = runners
    for binary in binaries:
        assert b"PC fixture 1" in invoke(binary, "--version").stdout
        source = tmp_path/binary.parent.name
        shutil.copytree(root/"Original Files", source)
        cd = ["--cdrom", root/"CD"] if optical else []
        work = tmp_path/(source.name+" a")
        invoke(binary, "--setup", "--no-dialog", "--data-directory", work, "--disc", source, *cd)
        a = work/"assets"
        b = setup(binary, tmp_path/(source.name+" b"), root/"owned.iso",
                  *(["--cdrom", root/"extra.iso", "--cdrom-label", "MY DISC"] if optical else []))
        source.rename(tmp_path/(source.name+" moved"))
        for assets in (a, b):
            assert (assets/"image.bin").read_bytes() == reference
            assert not (assets/"media/private.save").exists()
            assert json.loads((assets.parent/"installation.json").read_text()) == dict(version="PC fixture 1", assets="assets")
            receipt = json.loads((assets/"pc-content.json").read_text())
            assert receipt["sourceKind"] == ("folder" if assets==a else "iso")
            assert receipt["imageSha256"] == hashlib.sha256(reference).hexdigest()
            verify(binary, assets)
        key, tail = launch_defaults(optical)
        play = subprocess.run([binary, "--assets", a, "--data-directory", tmp_path/"user", "--addons", "off",
                               "--install-key", key, "--guest-args", tail, "--rewind-seconds", "60",
                               "--headless", "--no-dialog"], cwd=binary.parent, capture_output=True, timeout=15)
        assert play.returncode == 0 and b"W32 exit=0 frames=1 nonblank=1" in play.stderr, play.stderr
        assert b"hook_count=0" in play.stderr


def test_fail_closed(runners, tmp_path):
    root, optical, _, binaries = runners
    binary = binaries[0]
    source = tmp_path/"fresh"
    shutil.copytree(root/"Original Files", source)
    exe = source/("runblack.exe" if optical else "white.exe")
    cd = ["--cdrom", root/"CD"] if optical else []
    work = tmp_path/"attempt"
    def reject(code):
        setup(binary, work, exe, *cd, code=code)
        assert not work.exists() or not list(work.iterdir())

    if optical:
        setup(binary, work, exe, code=4)
        setup(binary, work, exe, *cd, "--cdrom-label", "WRONG", code=5)
    else:
        setup(binary, work, exe, "--cdrom", root, code=5)
    bad_iso = tmp_path/"bad.iso"
    data = bytearray((root/"owned.iso").read_bytes())
    data[-1] ^= 1  # changed outside any extracted member
    bad_iso.write_bytes(data)
    setup(binary, work, bad_iso, *cd, code=5)
    setup(binary, source/"nested", exe, *cd, code=5)
    assert not (source/"nested").exists()
    setup(binary, work, source/"private.save", *cd, code=5)
    for path, pos in [(exe, 1), (source/"Data/Scene.dat", 0), (source/"Plug Ins/X.dll", 0x409)]:
        raw = path.read_bytes()
        path.unlink()
        reject(4)
        path.write_bytes(raw[:pos]+bytes([raw[pos]^0x80])+raw[pos+1:])
        reject(5)
        path.write_bytes(raw)
    # Junctions exercise the filesystem reparse guard without symlink privileges.
    other = tmp_path/"other"
    (source/"Data").rename(other)
    junction = source/"Data"
    subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", junction, other], check=True)
    try:
        reject(5)
    finally:
        junction.rmdir()
    other.rename(junction)
    saves = work/"saves"
    saves.mkdir(parents=True)
    (saves/"player").write_bytes(b"old")
    (work/"assets.pending").mkdir()
    setup(binary, work, exe, *cd, code=1)
    assert (saves/"player").read_bytes() == b"old" and (work/"assets.pending").exists()
    assert not (work/"installation.json").exists()
    assets = setup(binary, tmp_path/"ok", exe, *cd)
    setup(binary, assets.parent, exe, *cd, code=1)
    verify(binary, assets)
    paths = ["image.bin", "media/Data/Scene.dat", "media/Plug Ins/X.dll", "pc-content.json"]
    for name in paths+(["disc/Read.me"] if optical else []):
        path = assets/name
        raw = path.read_bytes()
        if "/" in name:
            assert path.stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
            path.chmod(stat.S_IWRITE)
        path.unlink()
        verify(binary, assets, 4)
        path.write_bytes(raw[:-1]+bytes([raw[-1]^1]))
        verify(binary, assets, 5)
        path.write_bytes(raw)
    extra = assets/"media/unreviewed.dat"
    extra.write_bytes(b"extra")
    verify(binary, assets, 5)
    extra.unlink()
    receipt = assets/"pc-content.json"
    original = receipt.read_bytes()
    image = assets/"image.bin"
    raw = image.read_bytes()
    image.write_bytes(raw[:-1]+bytes([raw[-1]^1]))
    forged = hashlib.sha256(image.read_bytes()).hexdigest()
    receipt.write_bytes(original.replace(hashlib.sha256(raw).hexdigest().encode(), forged.encode()))
    verify(binary, assets, 5)
    receipt.write_bytes(original)
    image.write_bytes(raw)
    doc = json.loads(receipt.read_text())
    doc.update(discRoot="../elsewhere")
    receipt.write_text(json.dumps(doc))
    verify(binary, assets, 5)
    assert (saves/"player").read_bytes() == b"old"


def test_play_rejects_overrides(runners, tmp_path):
    root, optical, _, binaries = runners
    binary = binaries[1]
    cd = ["--cdrom", root/"CD"] if optical else []
    assets = setup(binary, tmp_path/"work", root/"Original Files", *cd)
    args = ["--assets", assets, "--data-directory", tmp_path/"user", "--headless", "--no-dialog"]
    for option in ("--image", "--media", "--cdrom", "--cdrom-label", "--guest-args", "--install-key",
                   "--addons", "--save", "--save-dir", "--sim-hz"):
        invoke(binary, *args, option, "60" if option=="--sim-hz" else "conflict", code=2)
    invoke(binary, "--assets", assets, "--data-directory", assets/"media/bad", "--no-dialog",
           "--headless", code=2)
    assert not (assets/"media/bad").exists()
    loose = binary.parent/"guest-args.txt"
    loose.write_text("unapproved")
    try:
        invoke(binary, *args, code=2)
    finally:
        loose.unlink()
    verify(binary, assets)
    for value in ("", "0x600", "800x-1", "1x2x24", "1x2junk", "65536x600", "--trace"):
        invoke(binary, *args, "--game-size", value, code=2)
    invoke(binary, *args, "--game-size", code=2)
    key, tail = launch_defaults(optical)
    for values in ([], ["--game-size", "1920x1080"], ["--game-size", "800x600x16"],
                   ["--install-key", key, "--guest-args", tail, "--game-size", "2560x1600x32"]):
        result = subprocess.run([binary, *args, *values], cwd=tmp_path, capture_output=True, timeout=15)
        assert result.returncode == 0 and b"W32 exit=0 frames=1 nonblank=1" in result.stderr, result.stderr


def test_base_checker(runners, tmp_path):
    """Set W32_BASE_CHECK to a read-only Base checkout with the PC draft."""
    if not os.getenv("W32_BASE_CHECK"):
        return
    base = Path(os.environ["W32_BASE_CHECK"])
    root, optical, _, binaries = runners
    (tmp_path/"scripts").mkdir()
    (tmp_path/"data").mkdir()
    script = tmp_path/"scripts/check-port.ps1"
    shutil.copyfile(base/"scripts/check-port.ps1", script)
    catalogue = json.loads((base/"tests/pc_catalogue.json").read_text())
    catalogue.update(owner="Phangrade-Ports", schema=1)
    (tmp_path/"data/catalogue.json").write_text(json.dumps(catalogue))
    cd = ["-CdRom", root/"CD", "-CdRomLabel", "MY DISC"] if optical else []
    game = "black-and-white" if optical else "black-and-white-2"
    # Let each shell discover its own built-in Microsoft.PowerShell.Utility.
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}
    for shell in ("powershell.exe", "pwsh.exe"):
        for binary, source in itertools.product(binaries, (root/"Original Files", root/"owned.iso")):
            result = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                                     script, "-Game", game, "-Executable", binary, "-Disc", source, *cd],
                                    cwd=tmp_path, env=env, text=True, capture_output=True, timeout=90)
            assert result.returncode == 0 and "PASS:" in result.stdout, result.stdout+result.stderr
