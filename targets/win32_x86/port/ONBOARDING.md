# Win32 static onboarding

Use private output and cache directories. Discovery retains mapped guest
images. The lift cache contains generated C and local instruction facts.
Keep both out of version control and release bundles.

## Generation

Run from the kit root in PowerShell. Repeat --dll in loader order and
declare dynamic packs as needed.

```powershell
$tools = 'targets/win32_x86/port/tools'
$env:W32_GEN_CACHE = "$private/generator"
python "$tools/gen_win32_x86.py" $exe --dll $dll --out "$private/pass1" --jobs 4
python "$tools/gen_win32_x86.py" $exe --dll $dll --out "$private/pass2" --jobs 4
python "$tools/gen_win32_x86.py" $exe --dll $dll --out "$private/reference" --jobs 1 --no-cache
```

The default worker count is one. W32_GEN_JOBS sets a default for Python
workers independently of W32_JOBS for C/C++. The default cache lives in
OUT/.w32-cache. --cache overrides W32_GEN_CACHE. --no-cache bypasses both
reads and writes. A changed mapped image invalidates the module. Changing
a function name invalidates its lift, while changing root boundaries can
affect other functions. Whole-program facts are solved afresh before every
emission. The parent writes shards in module and address order.

## Verification

Use an x64 VS shell with W32_SDL set to an x64 SDL3 SDK.

```powershell
$env:W32_JOBS = '2'
$env:W32_TEST_HOST_CACHE = "$private/host"
python -m pytest -q targets/win32_x86/tests/test_w32_core_apis.py
python -m pytest -q targets/win32_x86/tests/test_w32_parallel.py
python "$tools/verify_w32_plans.py" --roots "$private/roots.json" --cache "$private/host"
```

The verifier reads the PE files listed in [the pins](tools/w32_plans.json).
The roots JSON maps each top-level key to its installation directory, plus
`merged` to the merged BW2 executable. Both Q2 plans use the same PE set.
Alternatively, --plans DIR reads DIR/NAME/port.json for the ten plans,
including q2gl. The verifier checks guest exports statically and sends
system names to one synthetic all-pack process. It cannot prove selected
pack isolation, startup or gameplay. Run the full Win32 matrix once edits
are complete to exercise individual pack selections.

The shared test runtime cache holds one object set per compiler.
Only the registration unit includes w32_active.inc. Each D3D9 workload
starts with an empty DXBC directory on MSVC 14.44. The other compilers
reuse validated blobs. W32_DXBC_ALL_COLD=1 gives each leg a fresh directory.
