# Vector narration

Enable **Author’s Selection > Vector Narration** or pass `--addon skies_vector_narration=on`. It is on by default.
Use `--addons off` to force the original bitmap. For headless comparisons request screenshots explicitly,
for example `--headless --no-dialog --live-input off --size 1280x960 --shot-frames 600,850,905,980`.
Hash streams and normal automated checks keep this add-on unavailable.

The US English opening draws a 512 by 512 indexed card and grey bands. The add-on recognises their
texture and palette keys, projection, vertex layout and stage order. It samples the five row bands,
including partially opaque masks, at the height of the lettering. Each XFB consumes its own row
opacities. Skipping the cut, toggling the menu or resetting needs no guessed frame offset.

The bitmap still draws into the guest EFB. Only the display copy omits it. A DirectWrite texture replaces
the lettering after the XFB blit, at the final centred screen size. If the font or target cannot be prepared,
the original bitmap stays visible. An unexpected draw failure disables replacement for subsequent frames
until the next toggle. Other languages, dialogue and menus keep their original art.

The build needs the existing `Legacy/NativePort/Source` tree in this integration. The C++ leaf compiles only
the two host renderer sources and their text/layout headers listed in [cpp.json](cpp.json). It uses the
Windows SDK and Segoe UI. No scene simulation, guest patches, copied text or texture pack is required.
