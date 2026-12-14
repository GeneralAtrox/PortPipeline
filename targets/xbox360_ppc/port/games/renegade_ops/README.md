# Renegade Ops XBLA 58410ABE

The local integration uses the retail XEX with loaded SHA-256
6f6594c7c2c3c1f119c002de450b702d338ff9982fda6169336e963ba63afc5e.
The executable starts at 82160a00 and uses XDK 20764.6. The game files and all
generated code stay under the integration's private .work/ro directory.

## Local inputs

- data contains the verified STFS files, including default.xex, the four
  fragment DLLs, Shaders_F.shader_bundle and archives_xenon.
- ws is the executable workspace produced by x360setup.py setup --no-ghidra.
  The four module workspaces are named after the DLLs without their extension.
  Each has its own catalogue, image and translation cache.
- build/gen and each module's build/gen contain the translated functions.
  Use gen_xbox.py translate --all for each workspace. The first build
  translated the main image before defining the D3D boundaries. The runtime
  checks the boundary before invoking translated functions.
- Run join.py with the integration directory after translating. It merges
  function starts and import thunks, binds kernel variables to the executable's
  slots, writes the four .dll.bin images next to image.bin and converts the
  shader bundle. Running the single-image generator again replaces the tables.
  Repeat the join before linking.
- build/campaign.lib contains the compiled guest bundles. Separate guest
  objects are listed in build/fast-link.rsp. The strict host recipe uses
  build/vcpkg_installed/x64-windows, build/obj/shader_dxbc.obj and these
  local guest inputs. Rebuild the archive after changing guest code or the
  inlined guest memory accessors.
- Run rebuild.py with the integration directory from an empty staging
  directory. The host uses /W4 /WX and the linker uses /WX. The local sync
  key is renegadeops. SDL3.dll and xma_decoder.dll accompany the executable.

## Evidence

The Xenia Canary log lists FragmentBundle_F, GuiFragments_F, EffectFragments_F
and Pf2DFragments_F at the fixed addresses in xb_game.h. Each export directory
has base ordinal 1 and two entries. XTitleServerCreateEnumerator at 821805c0
calls XAM 590 at 82180664 with the Live message pair 58039 and 5803a. Its
failure branch at 8218066c leaves the other XAM enumerators independent.

The shader bundle contains 381 distinct keys, including a 102a1111 memory
export program. The two vertex programs with
key f51660f2 differ in operand order for a single addition. The join checks
both compiled vertex and domain programs and their input layout before
sharing the key. Pixel shaders f0a21a8d, f6107276 and fb81a56a use texture
gradients. Shader compilation alone cannot establish draw coverage.

The main catalogue has 43,562 ordinary starts. The joined table includes
43,630 main-image functions and 5,248 DLL functions. Check the public
symbols in the link map against the table with xb_catalog.py. For the
MSVC 14.44 archive, compile with /W4 /WX and /fp:strict. Use /Od for the
bundle containing the XML sort at 823100d0 (part_8231_0) and /O1 elsewhere.
The optimized sort lost a pointer during startup. Re-translate the DLLs
when changing the handling of branch islands or stack probes.

FMOD's stream callback at 8269cd68 submits its own XMA context batch at
829c7f78, in addition to the XAudio2 HAL function at 829890b0. Missing
the first path leaves the PCM reader spinning after the intro. The title
compares command buffer use at 8255b214 and 8255b254. Equal counts mark
the buffer empty at 8255b290 and suppress its replay at 8255a9c8.

The output is one 1024x720 anamorphic composite. Fit that composite to
16:9 on the requested display, with cleared margins. The runtime does
not expand the camera beyond the original view.

For GPU diagnostics, inspect the 256x256 terrain resolves before the
multisampled scene pass. The terrain vertex program fc72f4e8 exports
constant one to z and w using overlapping masks with RETAIN_PREV. The
full-screen triangle fb650d20 fetches a constant one for its z component
and exports it as w. The final colour correction samples a 32x32x32 tiled
volume in format 50. The five passes before the HUD use the same output
tiles as several smaller resolves, so inspect intermediate images as well
as the final draw count.

The final lighting pass writes 8_8_8_8_GAMMA, then the HUD uses the
same surface as raw 8_8_8_8. The host stores linear floats during scene
blending. Encode the surface with the Xenos piecewise curve when its
view changes, leaving alpha and subsequent UI draws alone. Compare the
convoy and beach scenes with Canary using an isolated offline profile.

Shader fc91ca99 follows a 1024-square depth resolve. Its 32,768 vertices
export 524,288 words into the two MiB sampled as a 16-bit shadow map in
slot 14. The post-process passes reuse this allocation for a 256x180
colour image. Match the physical range of the export to the shadow fetch
in the same frame. Use the resolved depth on the host so the comparison
samples read current data even though the depth buffer lives on the GPU.
