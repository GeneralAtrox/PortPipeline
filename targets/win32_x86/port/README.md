# Win32 runtime packs

Generate a PE32 workspace with `tools/gen_win32_x86.py`. The resulting `port.json`
lists optional packs in deterministic order. Core, shared x86 helpers and the
common host are implicit. The host still owns SDL, native audio output and the
CPU presenter. A host graphics library in the link response does not enable a
guest graphics API.

| Pack | Static imports |
| --- | --- |
| `ddraw` | DDRAW |
| `audio` | DSOUND or WINMM waveOut functions |
| `input` | DINPUT or DINPUT8 |
| `gdi` | GDI32 except GetStockObject alone |
| `net` | WSOCK32 or WS2_32 |

WINMM timers, USER32 key and mouse messages and the GDI32 GetStockObject
class helper remain in core. The selector records dependencies even for
unimplemented exports such as DINPUT8. Missing calls retain the unknown-import
diagnostic. OpenGL and Direct3D remain reserved for future packs. Requiring an
absent pack fails the build with its name.

Declare dynamic loads with pack names or DLL names. For example, from this folder

```powershell
py -3.12 tools/gen_win32_x86.py game.exe --out build --packs dsound.dll,ddraw
py -3.12 tools/w32_build.py build
```

Declarations are additive. The builder combines them with static imports, so a
missing or edited list cannot drop an imported pack. Rebuild after changing the
list. The compiler cache includes the generated registration and selected headers.
Only the current source list contributes linker inputs.

## Companion images and guest arguments

Repeat `--dll path` on the generator for every translated companion in the
media root. The runtime can only open packaged modules and registered system
exports. The pack list covers static imports across all modules. Both generator
and builder accept additional dynamic dependencies with `--packs`.

```powershell
py -3.12 tools/gen_win32_x86.py media/game.exe --dll media/renderer.dll --dll media/gameplay.dll --out build --packs ddraw,dsound
py -3.12 tools/w32_build.py build
build/w32_run.exe --image build/workspace/image.bin --media media --save saves --addons off --headless --guest-args "+map demo1"
```

The versioned W32B bundle binds original media hashes and page-aligned mapped
images to a single global IAT and dispatch table. Single-image generation still
writes raw PE memory. Use the same guest tail for recording and replay. Guest
UDP is process-local and external DNS and sends fail. GDI presents SRCCOPY to
screen DCs. The pixel format descriptors do not supply a GL implementation.
Wave output supports PCM with CALLBACK_NULL. Static TLS, delayed imports,
forwarded exports and circular companion initialization are unsupported.

## Adding a pack

1. Register DLL aliases in `PACK_DLLS` in `tools/w32_build.py` and add any
   per-export rule in `select_packs`.
2. Under `runtime/<name>/`, supply `api.inc` with `API(dll, Export, words, handler)`
   rows. Declare the corresponding `w_handler` functions in `w32_<name>.h`.
   Use unique export names and C file stems across the linked program.
3. Define `WState_<name>` for the per-object payload in that header. Use a
   scalar placeholder for a pack with no COM objects. Each COM class needs a
   unique nonzero type ID, a method function, optional destruction and a slot
   arity table. Arity counts the receiver. Unsupported slots have zero arity.
4. Define one immutable `const WPack w_pack_<name>` in a pack C file. Omit
   unused callbacks. Keep guest addresses and structure decoding in the API
   and COM adapters. Core handles guest stacks, dispatch, object identity and
   reference counts. Object payloads are snapshotted by value. Save additional
   rewind state with the pack's state callback. Keep host resources out of it.
5. Extend the import and standalone link tests. With `W32_MATRIX=1` and
   `W32_DEMO` pointing at the private demo PE, the Win32 suite covers three
   compilers, synthetic headless execution and sampled private code generation.
