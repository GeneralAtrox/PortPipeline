# Run only on an assigned build host, in a clean checkout. Input files stay read-only.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Revision,
    [Parameter(Mandatory)][string]$Game,
    [Parameter(Mandatory)][string]$SDL,
    [Parameter(Mandatory)][string]$MenuRoute,
    [string]$WhiteOrchardRoute,
    [string]$Profile,
    [switch]$MenuReviewed,
    [ValidateSet(1,2)][int]$Slot=1,
    [string]$Python='python'
)
$ErrorActionPreference='Stop'
# W64_VERIFY_HOSTS: comma-separated build machines. W64_VERIFY_PIN=1 pins each slot to its own ten threads.
$pin=$env:W64_VERIFY_PIN -eq '1'
if($env:COMPUTERNAME -notin ("$env:W64_VERIFY_HOSTS" -split ',')){throw 'Assigned build host required (W64_VERIFY_HOSTS)'}
if($WhiteOrchardRoute -and (!$MenuReviewed -or !$Profile)){
    throw '5B requires a reviewed menu gate and an authorized White Orchard profile'
}
$kit=(Resolve-Path -LiteralPath "$PSScriptRoot\..\..\..\..").Path
$head=git -C $kit rev-parse HEAD
if($LASTEXITCODE -or $head -ne $Revision){throw 'Wrong kit revision'}
$changes=git -C $kit status --porcelain
if($LASTEXITCODE -or $changes){throw 'Dirty checkout'}
$Game=(Resolve-Path -LiteralPath $Game).Path
$SDL=(Resolve-Path -LiteralPath $SDL).Path
$bin=Join-Path $Game 'bin\x64_dx12'
$image=Join-Path $bin 'witcher3.exe'
$sha='6d0d60127b4fdd9b06d7f4027350bcb2386c1d4b3369424bb41b5510ed5fa534'
$phys='89b0067b6e85fcf02c89cdeeb3de21a5fcbb8598e38e5b7e2655f316a6074091'
if((Get-FileHash -LiteralPath $image).Hash -ne $sha -or
   (Get-FileHash -LiteralPath "$bin\PhysX3Common_x64.dll").Hash -ne $phys){throw 'Unexpected game build'}
if(!(Test-Path -LiteralPath "$SDL\lib\SDL3.lib") -or !(Test-Path -LiteralPath "$SDL\bin\SDL3.dll")){
    throw 'Need a Win64 SDL3 triplet'
}
if(!(Test-Path -LiteralPath "$Game\content")){throw 'Missing authorized content'}
$root=(Resolve-Path -LiteralPath $env:TEMP).Path
$drive=(Get-Item -LiteralPath $root).PSDrive.Name
$job=Join-Path $root ('s5-'+[guid]::NewGuid().ToString('N'))
$gen="$job\gen"
$out="$job\build\w64_run.exe"
$run="$job\run"
$oldTemp=$env:TEMP
$oldTmp=$env:TMP
$oldBytecode=$env:PYTHONDONTWRITEBYTECODE
$oldVC=$env:VCVARS64
$oldAffinity=(Get-Process -Id $PID).ProcessorAffinity
function Copy-GuestTree([string]$Source,[string]$Destination){
    if((Get-Item -LiteralPath $Source).Attributes -band [IO.FileAttributes]::ReparsePoint){
        throw "Reparse point in input $Source"
    }
    $null=[IO.Directory]::CreateDirectory($Destination)
    foreach($item in Get-ChildItem -LiteralPath $Source -Force){
        if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Reparse point $item"}
        $dest=Join-Path $Destination $item.Name
        if($item.PSIsContainer){Copy-GuestTree $item.FullName $dest}
        elseif($item.Extension -notin '.exe','.dll','.com','.bat','.cmd','.ps1'){
            if((Get-PSDrive -Name $drive).Free -lt (50GB+$item.Length)){throw 'Disk guard'}
            Copy-Item -LiteralPath $item.FullName -Destination $dest
        }
    }
}
function Test-ReplayAudio([string]$Directory){
    # The desktop compares all 35 XRGB frames under --w64-trace. The PCM
    # counter is cumulative across restore, so compare the two adjacent runs.
    $tail=@(Get-Content -LiteralPath "$Directory\frames.csv" -Tail 71 |
        ConvertFrom-Csv -Header shown,frame,ticks,frequency,bytes,nonzero,draws,rate)
    if($tail.Count -ne 71){throw 'Incomplete replay trace'}
    $start=[long]$tail[0].bytes
    $middle=[long]$tail[35].bytes
    $length=$middle-$start
    if($length -le 0 -or $length -gt 16MB -or [long]$tail[70].bytes-$middle -ne $length){
        throw 'Unexpected replay PCM length'
    }
    for($i=1;$i -le 35;$i++){
        $a=$tail[$i]
        $b=$tail[35+$i]
        if($a.frame -ne $b.frame -or $a.rate -ne '48000' -or $b.rate -ne '48000' -or
           ([long]$a.bytes-$start) -ne ([long]$b.bytes-$middle)){throw "PCM timing mismatch at replay frame $i"}
    }
    $reader=[IO.BinaryReader]::new([IO.File]::OpenRead("$Directory\pcm.raw"))
    try{
        if($reader.BaseStream.Length -ne $middle+$length){throw 'Incomplete PCM trace'}
        $reader.BaseStream.Position=$start
        $first=$reader.ReadBytes([int]$length)
        $second=$reader.ReadBytes([int]$length)
        if(![Collections.StructuralComparisons]::StructuralEqualityComparer.Equals($first,$second)){
            throw 'Replayed PCM differs'
        }
    }finally{$reader.Dispose()}
}
function Invoke-GuestGate([string]$Stage,[string]$Route){
    $log="$job\$Stage.log"
    $result="$run\verified.txt"
    if(Test-Path -LiteralPath $result){Remove-Item -LiteralPath $result}
    Copy-Item -LiteralPath $Route -Destination "$run\route.txt" -Force
    $process=Start-Process -FilePath "$run\w64_run.exe" -WorkingDirectory $run -PassThru -WindowStyle Hidden -ArgumentList '--headless --warp --no-dialog --w64-verify --w64-trace' -RedirectStandardError $log
    try{
        if(!$process.WaitForExit(900000)){throw "$Stage timeout"}
        if($process.ExitCode -ne 0){throw "$Stage guest exit $($process.ExitCode)"}
        $proof=Get-Content -LiteralPath $result -Raw
        if($proof -notmatch '^fps=([0-9.]+) with_state_copies=([0-9.]+) nonzero=([1-9]\d*) rewind=match draws=([1-9]\d*)' -or
           [double]::Parse($Matches[1],[Globalization.CultureInfo]::InvariantCulture) -lt 30){
            throw "$Stage failed timing, replay or sound check"
        }
        Test-ReplayAudio $run
        $hashes=foreach($frame in 'menu','before','gameplay'){
            $path="$run\$frame.bmp"
            $bmp=[Drawing.Bitmap]::new($path)
            try{
                $colors=[Collections.Generic.HashSet[int]]::new()
                for($y=0;$y -lt $bmp.Height;$y+=8){
                    for($x=0;$x -lt $bmp.Width;$x+=8){$null=$colors.Add($bmp.GetPixel($x,$y).ToArgb())}
                }
                if($colors.Count -lt 32){throw "$Stage low-color capture $frame"}
            }finally{$bmp.Dispose()}
            (Get-FileHash -LiteralPath $path).Hash
        }
        if(($hashes | Sort-Object -Unique).Count -ne 3){throw "$Stage duplicate captures"}
        Write-Output "$Stage $proof $hashes"
    }finally{
        if(!$process.HasExited){$process.Kill();$process.WaitForExit()}
        Get-Content -LiteralPath $log -Tail 20
    }
}
if((Get-PSDrive -Name $drive).Free -lt 50GB){throw 'Disk guard'}
$null=New-Item -ItemType Directory -Path $job
try{
    $env:TEMP=$env:TMP=$job
    $env:PYTHONDONTWRITEBYTECODE='1'
    if($pin){
        $mask=if($Slot -eq 1){0x3ff}else{0xffc00}
        if(($oldAffinity.ToInt64() -band $mask) -ne $mask){throw 'Assigned CPU mask unavailable'}
        (Get-Process -Id $PID).ProcessorAffinity=[IntPtr]$mask
    }
    if(!$env:VCVARS64){
        $installer=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer'
        $vs=& "$installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if(!$vs){throw 'MSVC x64 required'}
        $env:VCVARS64=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    }
    & $Python -c "import sys; sys.path.insert(0,sys.argv[1]); from build_saturn import FLAGS; sys.exit(0 if {'/W4','/WX'} <= set(FLAGS) else 1)" "$kit\port\tools"
    if($LASTEXITCODE){throw 'Strict compiler flags required'}
    & $Python "$PSScriptRoot\gen_win64_x64.py" $image $gen --guest-dir $bin --addons off
    if($LASTEXITCODE){throw 'Generation failed'}
    $m=Get-Content -LiteralPath "$gen\port.json" -Raw | ConvertFrom-Json
    if($m.modules.Count -ne 2 -or $m.modules[0].sha256 -ne $sha -or $m.modules[1].sha256 -ne $phys -or
       $m.modules[0].functions -ne 148984 -or $m.modules[1].functions -ne 3747 -or
       $m.entries -ne 6869383 -or $m.units.Count -ne 25196 -or $m.imports.Count -ne 1044 -or
       $m.space_gib -ne 128 -or $m.dynamic.Count -ne 30 -or !($m.dynamic | Where-Object {
           $_.dll -eq 'advapi32.dll' -and $_.name -eq 'SystemFunction036' -and $_.pack -eq 'winapi'
       }) -or !($m.dynamic | Where-Object {
           $_.dll -eq 'kernel32.dll' -and $_.name -eq 'FlsGetValue2' -and $_.pack -eq 'platform'
       }) -or $m.arena_mib -ne 4096 -or $m.functions -ne 152731 -or
       $m.unresolved -or $m.hook_count -or $m.refused -or $m.addons -ne 'off'){throw 'Unexpected closure'}
    $buildArgs=@("$PSScriptRoot\w64_build.py",$gen,'--exe',$out,'--addons','off','--sdl',$SDL)
    & $Python @buildArgs --plan-only
    if($LASTEXITCODE){throw 'Planning failed'}
    $plan=Get-Content -LiteralPath "$job\build\link.rsp" -Raw
    foreach($pack in 'd3d12','vendor','input','platform','xaudio2','offline','eh'){
        if(!$plan.Contains("obj_$pack\")){throw "Missing pack $pack"}
    }
    if($plan -match 'obj_(d3d11|sdl2|sdl3|opengl|vulkan)\\'){throw 'Unexpected pack'}
    & $Python "$kit\tools\jobreg.py" run --why 'Stage 5 translated host link' --commit $head -- $Python @buildArgs
    if($LASTEXITCODE){throw 'Build failed'}
    $null=New-Item -ItemType Directory -Path "$run\saves" -Force
    foreach($file in 'w64_run.exe','SDL3.dll','image.bin'){
        Copy-Item -LiteralPath "$job\build\$file" -Destination $run
    }
    foreach($dir in 'content','dlc','bin'){
        if(Test-Path -LiteralPath "$Game\$dir"){Copy-GuestTree "$Game\$dir" "$run\assets\$dir"}
    }
    Add-Type -AssemblyName System.Drawing
    Invoke-GuestGate '5A-cold' $MenuRoute
    Invoke-GuestGate '5A-warm' $MenuRoute
    if($WhiteOrchardRoute){
        Copy-GuestTree $Profile "$run\saves"
        Invoke-GuestGate '5B-WhiteOrchard' $WhiteOrchardRoute
    }
}finally{
    $env:TEMP=$oldTemp
    $env:TMP=$oldTmp
    $env:PYTHONDONTWRITEBYTECODE=$oldBytecode
    $env:VCVARS64=$oldVC
    try{if($pin){(Get-Process -Id $PID).ProcessorAffinity=$oldAffinity}}finally{
        $resolved=(Resolve-Path -LiteralPath $job).Path
        if((Split-Path -Parent $resolved) -eq $root -and (Split-Path -Leaf $resolved) -match '^s5-[0-9a-f]{32}$'){
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
