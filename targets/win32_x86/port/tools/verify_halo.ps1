# Run on a reserved interactive desktop. F7 marks first scene, play start, play end.
# The other entry scripts reuse this verifier and its evidence gates.
[CmdletBinding(PositionalBinding=$false)]
param(
    [Parameter(Mandatory,Position=0)][string]$Media,
    [ValidatePattern('^[a-fA-F0-9]{40}$')][string]$Revision,  # git archive only
    [ValidateSet(1,2)][int]$Slot = 1,
    [Parameter(ValueFromRemainingArguments)][string[]]$CompilerArgs,
    [Alias('guest-compiler')][ValidateSet('clang-cl','msvc')][string]$GuestCompiler = 'clang-cl',
    [ValidateRange(1,10)][int]$Jobs = 2,
    [switch]$ThinLTO,
    [string]$Python = 'python',
    [string]$Merged,
    [string]$CdRom,
    [ValidatePattern('^[A-Za-z0-9_. -]{1,32}$')][string]$CdRomLabel,
    [ValidateSet('NOFULLSCREEN','NOFULLSCREEN NEWGAME')][string]$GuestArgs,
    [ValidateSet('halo','fable','bw1','bw2','q2_gl')][string]$Game = 'halo'
)
$ErrorActionPreference = 'Stop'
if ($CompilerArgs) {
    if ($CompilerArgs.Count -ne 2 -or $CompilerArgs[0] -ne '--guest-compiler' -or
        $CompilerArgs[1] -cnotin 'clang-cl','msvc' -or $PSBoundParameters.ContainsKey('GuestCompiler')) {
        throw 'Use --guest-compiler clang-cl or --guest-compiler msvc'
    }
    $GuestCompiler = $CompilerArgs[1]
}
$GuestCompiler = $GuestCompiler.ToLowerInvariant()
if ($ThinLTO -and ($GuestCompiler -ne 'clang-cl' -or $env:W32_LTCG -eq '1')) {
    throw 'ThinLTO requires clang-cl with W32_LTCG disabled'
}
$hostName = [Environment]::MachineName
# W32_VERIFY_HOSTS: comma-separated test machines. W32_VERIFY_PIN=1 pins each slot to its own ten threads.
if ($hostName -notin ("$env:W32_VERIFY_HOSTS" -split ',')) { throw "$hostName is not in W32_VERIFY_HOSTS" }
$pin = $env:W32_VERIFY_PIN -eq '1'
if (-not [Environment]::UserInteractive) { throw 'Live verification needs an interactive desktop' }
$source = (Resolve-Path -LiteralPath $Media).ProviderPath
if (-not (Test-Path -LiteralPath $source -PathType Container)) { throw 'Media must be a directory' }
if ($CdRomLabel -and !$CdRom) { throw 'A disc label requires -CdRom' }
if ($GuestArgs -and $Game -ne 'bw2') { throw '-GuestArgs is for BW2 only' }
if ($CdRom) {
    $CdRom = (Resolve-Path -LiteralPath $CdRom).ProviderPath
    if (!(Test-Path -LiteralPath $CdRom -PathType Container)) { throw 'CD-ROM must be a directory' }
}
if ($Game -eq 'bw2' -and $Merged) { $Merged = (Resolve-Path -LiteralPath $Merged).ProviderPath }
if (!$Merged) { $Merged = '-' }
$kit = (Resolve-Path "$PSScriptRoot\..\..\..\..").ProviderPath
$root = Join-Path ([IO.Path]::GetPathRoot([Environment]::SystemDirectory)) 'w32v'
[void][IO.Directory]::CreateDirectory($root)
if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Linked build root' }
$leaf = "w32_" + $Game + "_" + [guid]::NewGuid().ToString('N')
$job = Join-Path $root $leaf
$process = [Diagnostics.Process]::GetCurrentProcess()
$affinity = $process.ProcessorAffinity
$envBefore = @{}
foreach ($key in 'TMP','TEMP','W32_JOBS','PYTHONDONTWRITEBYTECODE') {
    $envBefore[$key] = [Environment]::GetEnvironmentVariable($key)
}
[void](New-Item -ItemType Directory -Path $job)
try {
    if ($pin) {
        $mask = if ($Slot -eq 1) { 0x3ff } else { 0xffc00 }
        $process.ProcessorAffinity = [IntPtr]$mask
        if ($process.ProcessorAffinity.ToInt64() -ne $mask) { throw 'Affinity mismatch' }
    }
    $env:TMP = $env:TEMP = $job
    $env:W32_JOBS = "$Jobs"
    $env:PYTHONDONTWRITEBYTECODE = '1'
    $driver = Join-Path $job 'verify.py'
    @'
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zlib

DX9 = "ddraw audio input gdi net d3d_common d3d9"
BW1_DLLS = [
    ("binkw32.dll", 0x10000000), ("IFC22.dll", 0x10100000), ("LHaudiodllR.dll", 0x10300000),
    ("LHDialogLib.dll", 0x10400000), ("LHLogR.dll", 0x10500000), ("LHMultiplayerR.dll", 0x10600000),
    ("MFC42D.DLL", 0x10700000), ("MSVCRTD.DLL", 0x10800000), ("QMixer.dll", 0x18000000),
    ("Plug Ins/ScriptLibraryR.dll", 0x10900000), ("wearasr.dll", 0x10A00000)]
PROFILES = {
    "bw1": ("BlackAndWhite", ["runblack.exe", *(dll for dll,_ in BW1_DLLS)],
            "d3d7", "ddraw audio input gdi net d3d_common d3d7", 43607, 2571,
            "346d6201f8ead6c3b5567f1a898f072453891bdffa877844f465fd8c92f19b7e",
            "-NOINETCONN", r"Software\Lionhead Studios Ltd\Black & White",
            ["Land1.lnd","Land1.txt","AllMeshes.g3d","AllAnims.anm","challenge.chl"], "Land 1 with hand control"),
    "halo": ("HaloTrial", "halo.exe binkw32.dll vorbisfile.dll ogg.dll vorbis.dll msvcr71.dll "
             "Strings.dll Eula.dll Keystone.dll ksimeui.dll controls/Controls.dll SETUPENU.DLL",
             "ddraw,audio,input,gdi,net,d3d9", DX9, 18634, 1246,
             "7c44862068721cdcc244387b447ae090f96b0c6bc821780ff3b77ce17d9eef49",
             "-window -nonetwork -novideo -vidmode 800,600,60 -useff", "", ["b30.map"], "Campaign b30"),
    "fable": ("FableTLC", "Fable.exe ConfigDetect.dll Eula.dll strings.dll msvcp71.dll msvcr71.dll",
              "ddraw", DX9+" d3dx9", 55949, 936,
              "153d35986315beab0cbb0b9155a4fac64e03a3b25522448efee4a0365d47f590",
              "", r"Software\Microsoft\Microsoft Games\Fable\1.0",
              ["FinalAlbion.wad","OAKVALE.OGG"], "Oakvale with child control"),
    "bw2": ("BlackAndWhite2", "white.exe dbghelp.dll PlugIns/ScriptLibraryR.dll binkw32.dll",
            "", DX9+" d3dx9", 51938, 872,
            "8a115a8812097756b39439abdce51a1a267e6a4b6b949dcb2dde0089297fe355",
            "NOFULLSCREEN", r"Software\Electronic Arts\Black and White 2",
            ["Everything.stuff","Land1.bwe","Land1.ter","Land1.chl"], "Land 1 with hand control"),
    "q2_gl": ("QuakeIITest-GL", "q2test.exe ref_soft.dll ref_gl.dll gamex86.dll",
              "ddraw,dsound,gl", "ddraw audio gdi net gl", 3236, 331,
              "96f7059daf7c5e6473da25f2178fb38a96363ee937bc96e07ecd56d9f1d09431",
              "+set vid_ref gl +set gl_driver opengl32 +set gl_mode 3 +set vid_fullscreen 0 +map demo1",
              "", ["pak0.pak"], "demo1 using ref_gl")
}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def capture(job, which, name, frame):
    width, height, rgb, visible, *_ = frame
    bmp = (job/f"route_{which}.bmp").read_bytes()
    require(visible and bmp[:2] == b"BM" and struct.unpack_from("<iiHHI",bmp,18) ==
            (width,height,1,24,0), "Blank or invalid route capture")
    offset, = struct.unpack_from("<I",bmp,10)
    rows, value = bytearray(), 2166136261
    for y in reversed(range(height)):
        start = offset+y*((width*3+3)&~3)
        bgr = bmp[start:start+width*3]
        require(len(bgr)==width*3, "Truncated BMP")
        pixels = bytearray(width*4)
        pixels[::4],pixels[1::4],pixels[2::4] = bgr[::3],bgr[1::3],bgr[2::3]
        for byte in pixels:
            value = ((value^byte)*16777619)&0xffffffff
        line = bytearray(width*3)
        line[::3],line[1::3],line[2::3] = bgr[2::3],bgr[1::3],bgr[::3]
        rows += b"\0"+line
    require(f"{value:08x}"==rgb, "Capture does not match the presented XRGB hash")

    def chunk(kind, data):
        return struct.pack(">I",len(data))+kind+data+struct.pack(">I",zlib.crc32(kind+data))

    path = job/(name+".png")
    header = struct.pack(">IIBBBBB",width,height,8,2,0,0,0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",header)+chunk(b"IDAT",zlib.compress(rows))+chunk(b"IEND",b""))
    require(zlib.decompress(path.read_bytes()[41:-16])==rows, "PNG round trip")
    return path.name,digest(path)


def verify(job, game, resources, log):
    def evidence(pattern):
        m = re.search(pattern,log,re.M|re.I)
        require(m, "Missing evidence for "+pattern)
        return m

    first = int(evidence(r"^route first=(\d+)$")[1])
    begin,end,us,nz = map(int,evidence(r"^route begin=(\d+) end=(\d+) elapsed_us=(\d+) nonzero=(\d+)$").groups())
    require(0<first<begin<end and us>=10_000_000 and nz>0, "Need 10 seconds of audible gameplay")
    frames = {int(n):(int(w),int(h),rgb,int(vis),int(ms),pcm,int(samples))
              for n,w,h,rgb,vis,ms,pcm,samples in re.findall(
                  r"^frame=(\d+) size=(\d+)x(\d+) .*?xrgb=(\w+) nonblank=(\d+) ms=(\d+) audio=(\w+) samples=(\d+)$",log,re.M)}
    changed = sum(frames[i][3] and frames[i][2]!=frames[i-1][2] for i in range(begin+1,end+1))
    distinct = len({frames[i][2] for i in range(begin+1,end+1) if frames[i][3]})
    require(min(changed,distinct)*1_000_000>=30*us, f"Below 30 changing frames/s ({changed}, {distinct}, {us} us)")
    require(all(frames[end][i]>frames[begin][i] for i in (4,6)) and frames[end][5]!=frames[begin][5],
            "Clock or PCM stalled")
    for resource in resources:
        evidence(r"^read (?:.*[\\/])?"+re.escape(resource)+r" [1-9]\d*$")
    if game=="q2_gl":
        evidence(r"^DllMain ref_gl\.dll reason=1 ")
        evidence(r"^import opengl32\.dll!wglCreateContext$")
        require(not re.search(r"^DllMain ref_soft\.dll reason=1 ",log,re.M|re.I), "Software fallback")
    else:
        if game=="bw1":
            evidence(r"^import ddraw\.dll!DirectDrawCreateEx$")
            for group in ("Music","SFX","Dialogue"):
                evidence(r"^read (?:.*[\\/])?"+group+r"[\\/].*\.sad [1-9]\d*$")
        else:
            evidence(r"^import d3d9\.dll!Direct3DCreate9$")
        evidence(fr"^historical GPU pick frame={end-1}$")
        evidence(r"^route pixel=\d+,\d+ draw=\d+ guest=(?!00000000)[a-f0-9]{8} layers=[1-9]\d*$")
    if game in ("bw1","bw2"):
        evidence(r"^DllMain (?:.*[\\/])?ScriptLibraryR\.dll reason=1 ")
    for event,n in (("preview cancelled",end),("rewind committed",end-1)):
        evidence(fr"^{event} frame={n} xrgb={frames[n][2]} audio={frames[n][5]}\b")
    evidence(fr"^W32 exit=0 frames={end-1} nonblank=[1-9]\d* ms=\d+ hook_count=0$")
    evidence(fr"^pcm={frames[end-1][5]}$")
    shots = dict(capture(job,key,game+"_"+label,frames[n])
                 for key,label,n in [("first","first",first),("last","gameplay",end)])
    return dict(first=first,begin=begin,end=end,rewind=end-1,host_us=us,fps=(end-begin)*1e6/us,
                changing_fps=changed*1e6/us,distinct_fps=distinct*1e6/us,nonzero=nz,pcm=frames[end][5],shots=shots)


def build_port(tools, out, expected, compiler, thin_lto):
    sys.path.insert(0,str(tools))
    import w32_build as build
    packs,sources = build.build_inputs(out)
    require(packs==expected, "Unexpected pack selection")
    env,sdl = build.environment("14.44"),build.sdk(out)
    clang = compiler=="clang-cl"
    if clang:
        require((Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin/clang-cl.exe").is_file(),
                "clang-cl unavailable. Specify -GuestCompiler msvc to use MSVC.")
    guest = [p for p in sources if p.parent==out/"src"]
    require(guest and set(sources)==set(guest+build.runtime(packs)), "Unexpected source inputs")
    # compile_units enforces /W4 /WX /fp:strict and rejects emitted warnings.
    objects = build.compile_units(out,build.host()+build.runtime(packs),env,sdl,packs=packs)
    objects += build.compile_units(out,guest,env,sdl,clang,packs=packs,thin_lto=thin_lto)
    require(len(objects)==len(set(objects)), "Object name collision")
    build.link(out,objects,env,sdl,thin_lto=thin_lto)
    rsp = (out/"link.rsp").read_text(encoding="utf-16").splitlines()
    actual = {Path(line.strip('"')).stem for line in rsp if line.endswith('.obj"')}
    require(actual=={p.stem for p in objects}, "Link inputs differ")
    for folder in build.RUNTIME.iterdir():
        if folder.is_dir() and folder.name not in ["core",*packs]:
            require(not any(p.stem in actual for p in folder.glob("*.c")), "Pack leak "+folder.name)


def route_options(game, guest_args, cdrom, label):
    options = []
    if game=="bw1":
        options.extend(["--guest-args","-NEWGAME -NOINETCONN"])
    if guest_args:
        require(game=="bw2" and guest_args in ("NOFULLSCREEN","NOFULLSCREEN NEWGAME"), "Invalid BW2 arguments")
        options.extend(["--guest-args",guest_args])
    if cdrom:
        options.extend(["--cdrom",cdrom])
    if label:
        require(cdrom and re.fullmatch(r"[A-Za-z0-9_. -]{1,32}",label), "Invalid disc label or missing disc")
        options.extend(["--cdrom-label",label])
    return options


def play_command(args, cdrom, label=None):
    line = '@echo off\n'
    disc = ""
    if cdrom:
        line += 'setlocal DisableDelayedExpansion\nchcp 65001 >nul\n'
        # Quote metacharacters even without spaces. Forward slashes avoid
        # escaping the closing quote for a mounted volume root.
        disc = ' --cdrom "'+cdrom.as_posix().replace("%","%%")+'"'
        if label:
            disc += ' --cdrom-label "' + label + '"'
    return line+'cd /d "%~dp0"\n"%~dp0w32_run.exe" '+subprocess.list2cmdline(args)+disc+'\n'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("kit",type=Path)
    ap.add_argument("game",choices=PROFILES)
    ap.add_argument("source",type=Path)
    ap.add_argument("merged")
    ap.add_argument("--guest-compiler",choices=["clang-cl","msvc"],required=True)
    ap.add_argument("--compile",action="store_true")
    ap.add_argument("--thin-lto",action="store_true")
    ap.add_argument("--revision")
    ap.add_argument("--cdrom",type=Path)
    ap.add_argument("--cdrom-label")
    ap.add_argument("--guest-args")
    a = ap.parse_args()
    job = Path(__file__).resolve().parent
    root,tools,out = job.parent,a.kit/"targets/win32_x86/port/tools",job/"build"
    game = a.game
    name,modules,declare,packs,roots,slots,image,tail,key,resources,scene = PROFILES[game]
    options = route_options(game,a.guest_args,a.cdrom,a.cdrom_label)
    if a.cdrom:
        require(a.cdrom.is_dir() and not a.cdrom.is_relative_to(job), "Invalid disc path")
    if a.compile:
        build_port(tools,out,packs.split(),a.guest_compiler,a.thin_lto)
        return

    require(sys.version_info>=(3,12) and struct.calcsize("P")==8, "Python 3.12 x64 required")
    revision = a.revision
    if (a.kit/".git").exists():
        head = subprocess.check_output(["git","-C",a.kit,"rev-parse","HEAD"],text=True).strip()
        require(not revision or head==revision.lower(), "Checkout revision mismatch")
        revision = head
        require(not subprocess.check_output(["git","-C",a.kit,"status","--porcelain","--untracked-files=no"]),
                "Use a clean kit checkout")
    require(revision, "Pass -Revision with the full commit ID of the kit archive")
    stage = root/"playtest"/(name+"-w32-port")
    pending = job/"unsigned"
    show = pending/"showcase"
    media = pending/"media"
    source = a.source.resolve(strict=True)
    require(not stage.exists() and not job.is_relative_to(source) and not source.is_relative_to(job),
            "Existing stage or unsafe media root")
    show.mkdir(parents=True)

    def ignore(folder, entries):
        for f in entries:
            p = Path(folder)/f
            require(not p.is_symlink() and not p.is_junction(), "Linked media "+str(p))
        return [f for f in entries if game=="bw2" and a.merged!="-" and Path(folder)==source and f.lower()=="white.exe"]

    shutil.copytree(source,media,ignore=ignore)
    if game=="bw2":
        if a.merged!="-":
            shutil.copyfile(a.merged,media/"white.exe")
        require(digest(media/"white.exe")=="960cf90443e6f03602f3ba94cb7a3563529ce0cc974cabc488808b5fcde22821",
                "Supply the pinned M60 using -Merged")
    names = modules if game=="bw1" else modules.split()
    cmd = [tools/"gen_win32_x86.py",media/names[0],"--out",out]
    if declare:
        cmd.extend(["--packs",declare])
    if game=="fable":
        cmd.extend(["--dll-stride","0x100000"])
    for i,dll in enumerate(names[1:]):
        cmd.extend(["--dll",media/dll])
        if game=="bw1":
            cmd.extend(["--dll-base",hex(BW1_DLLS[i][1])])
        if game=="bw2":
            cmd.extend(["--dll-base",["0x2800000","0x10000000","0x18000000"][i]])

    def registered(reason, args):
        subprocess.run([sys.executable,a.kit/"tools/jobreg.py","run","--commit",revision,"--why",game+" "+reason,
                        "--",sys.executable,*args],cwd=a.kit,check=True)

    registered("translate pinned guest images",cmd)
    m = json.loads((out/"port.json").read_text())
    require((m["emitted"],len(m["roots"]),m["refused"],m["hook_count"],len(m["imports"])) ==
            (roots,roots,0,0,slots) and m["packs"]==packs.split(), "Unexpected translation or pack plan")
    require(digest(out/"workspace/image.bin")==image==m["image_sha256"], "Wrong image identity")
    registered("strict runner build",[__file__,*sys.argv[1:],"--compile"])
    for p in (out/"w32_run.exe",out/"SDL3.dll",out/"workspace/image.bin"):
        shutil.copy2(p,pending)
    if tail:
        (pending/"guest-args.txt").write_text(tail+"\n",encoding="ascii")
    args = ["--addons","off"]+(["--install-key",key] if key else [])
    print(f"Press F7 at the first scene. Reach {scene}, press F7, move and play 12+ seconds, then F7 again.",
          flush=True)
    # Keep guest DLLs out of the runner directory and the native search path.
    command = [pending/"w32_run.exe",*args,"--wall-clock","--trace-route","--save",job/"save","--verify-route","live"]
    # The live direct-start override must never force a new game on later launches.
    command.extend(options)
    trace = job/"route.log"
    try:
        with trace.open("wb") as log:
            subprocess.run(command,cwd=job,stderr=log,check=True,timeout=1800)
        proof = verify(job,game,resources,trace.read_text(errors="replace"))
    except Exception:
        with trace.open("rb") as log:
            log.seek(max(0,trace.stat().st_size-4096))
            print(log.read().decode(errors="replace"),file=sys.stderr)
        raise
    require(input(f"Confirm {scene}, visible motion, working controls and clean sound. Type PASS to stage: ")=="PASS",
            "No live acceptance")
    for file,sha in proof["shots"].items():
        shutil.copyfile(job/file,show/file)
        require(digest(show/file)==sha, "Showcase copy mismatch")
    proof.update(commit=revision,compiler=a.guest_compiler,thin_lto=a.thin_lto,packs=m["packs"],hook_count=m["hook_count"],
                 runner=digest(pending/"w32_run.exe"),image=image,game=game,unsigned=True)
    (pending/"verification.json").write_text(json.dumps(proof,indent=2))
    (pending/"Play.cmd").write_text(play_command(args,a.cdrom,a.cdrom_label),encoding="utf-8")
    stage.parent.mkdir(exist_ok=True)
    pending.rename(stage)
    print(stage, json.dumps(proof))


if __name__=="__main__":
    main()
'@ | Set-Content -LiteralPath $driver -Encoding Ascii
    $options = @('--guest-compiler',$GuestCompiler)
    if ($ThinLTO) { $options += '--thin-lto' }
    if ($CdRom) { $options += @('--cdrom',$CdRom) }
    if ($CdRomLabel) { $options += @('--cdrom-label',$CdRomLabel) }
    if ($GuestArgs) { $options += @('--guest-args',$GuestArgs.ToUpperInvariant()) }
    if ($Revision) { $options += @('--revision',$Revision) }
    & $Python $driver $kit $Game $source $Merged @options
    if ($LASTEXITCODE) { throw "Verification failed with status $LASTEXITCODE" }
} finally {
    foreach ($key in $envBefore.Keys) { [Environment]::SetEnvironmentVariable($key,$envBefore[$key]) }
    try {
        if ($pin) { $process.ProcessorAffinity = $affinity }
    } finally {
        $item = Get-Item -LiteralPath $job -Force
        if ($item.FullName -ne "$root\$leaf" -or $item.Parent.FullName -ne $root -or
            ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unsafe scratch target' }
        Remove-Item -LiteralPath $item.FullName -Recurse -Force
        if (Test-Path -LiteralPath $job) { throw 'Scratch remains' }
        if (Get-ChildItem -LiteralPath $root -Force | Where-Object Name -eq $leaf) { throw 'Scratch still listed' }
        Write-Host "Removed and verified $job"
    }
}
