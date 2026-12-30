"""Recognize Xbox D3D8LTCG entry points from relocation-independent code.

Nearest existing: xbp_bound.py - resolves SDK symbols and sections. Entries
here supply the register ABI when an SDK signature is absent.
"""
import pathlib
import re


def boundary_complete(roles, signatures):
    """Refuses a dispatch table without the device create or the present. Without them the game's D3D calls reach
    unnamed `D3D8@` entries the host answers with 0, so an out-pointer stays 0 and the first resource release reads the
    null page (NHL Hitz 2003, 2026-12-20: built without its signatures report, 0 frames)."""
    missing = [r for r in ("d3d_create", "present") if r not in roles]
    if missing:
        hint = (f"the signatures report {signatures} did not supply them: check it is this XBE's" if signatures else
                'no XDK signatures report was given: pass --xdk-signatures CSV or set "xdk_signatures" in game.json')
        raise SystemExit(f"refused: the library boundary has no {' or '.join(missing)} entry; {hint}")

def ltcg_roles(ws, purge, have):
    """Recover the vertex shader constructor, buffer lock, and array draw."""
    out, regs = {}, {}
    shader_start = bytes.fromhex("5153558b6c241485ed5674100fb745000fb74d028944240c")
    shader_end = bytes.fromhex("c1eb028bc389460cc7848614010000000000008b44241c83ce0189305e5d33c05b59c21000")
    lock_start = re.compile(rb"\x53\x8a\x5c\x24\x08\xf6\xc3\x10\x75.\x56\x8b\x35.{4}\x8b\x06\x3b\x46\x04", re.S)
    lock_return = bytes.fromhex("8b47040d00000080c20400")
    draw_start = re.compile(rb"\x53\x55\x8b\x2d.{4}\x56\x57\x6a\x00\x55\x8b\xf8\x8b\xd9\xe8.{4}", re.S)
    draw_packet = bytes.fromhex("8b4c2414c1e612c700fc17040081c610180040")
    additional = (
        # SetPixelShader uploads the eight alpha inputs followed by 32
        # combiner words. The constant setter tests the definition's C0
        # mapping at +0xe4 and emits individual factor writes.
        ("D3DDevice_SetPixelShader", 4, 0, "51538b1d", "c700600220008d7804b9080000008bf5f3a5c74024600a8000"),
        ("D3DDevice_SetPixelShaderConstant", 12, 0, "558bec83ec088b15", "8b5df8338be4000000f6c10f75128935"),
        ("D3DDevice_SetPixelShaderConstant", 12, 0, "83ec24a1", "894424088b80700300008b48088b44243085c0894c24048b4c242c"),
        ("D3D_BlockOnResource", 0, 1, "568b35", "85f6747f8b108bca81e10000070081f900000500"),
        ("D3DDevice_EndVisibilityTest", 0, 0x1, "56e8", "c700cc170800c7400400000000"),
        ("D3DDevice_GetVisibilityTestResult", 4, 0x201, "8bd0568b35", "b8280876885ec20400"),
        ("D3DDevice_EndStateBlock", 4, 0, "558bec83ec1c5356", "83c33c"),
        ("D3DDevice_ApplyStateBlock", 4, 0, "5355568b7424105733ff33db", "5f5e5d5bc20400"),
        ("D3DDevice_SetShaderConstantMode", 0, 0x1, "a810538b1d", "c700a41e040057c740043c000000"),
        # source rectangle in EAX; ends by setting PVIDEO_STOP (0x8908) and PVIDEO_BUFFER (0x8700)
        ("D3DDevice_UpdateOverlay", 16, 0x10, "83ec0853558b6c241856578bf8a1", "c78608890000ffffff07"),
    )
    # XInputSetState tests the device flags, writes the XID report ID and
    # size to XINPUT_FEEDBACK, then calls the relocated USB submit routine.
    feedback = bytes.fromhex("8b4c24048d81a30000008b10f642282074056a5758eb19"
                             "8b542408806240008b008b400c8a000402884241e8")
    for addr in ws.starts:
        off = addr - ws.base
        if (addr not in have and ws.buf.startswith(feedback, off)
                and ws.buf.startswith(b"\xc2\x08\x00", off + len(feedback) + 4) and purge(addr) == 8):
            out[addr] = ("xin_other", 8, "XInputSetState")
            continue
        if addr in have or not (section := ws.section(addr)) or section["name"].upper() != "D3D":
            continue
        code = ws.buf[addr - ws.base:ws.limit(addr) - ws.base]
        # Texture methods can be tail thunks to the corresponding PixelJar method.
        if len(code) >= 5 and code[0] == 0xE9:
            target = addr + 5 + int.from_bytes(code[1:5], "little", signed=True)
            if have.get(target) == ("d3d", 24, "D3D::PixelJar::Lock2DSurface") and purge(addr) == 24:
                out[addr] = ("d3d", 24, "D3DCubeTexture_LockRect")
            elif have.get(target) == ("d3d", 12, "D3D::PixelJar::Get2DSurfaceDesc") and purge(addr) == 12:
                out[addr] = ("d3d", 12, "D3DTexture_GetLevelDesc")
        elif code.startswith(shader_start) and shader_end in code and purge(addr) == 16:
            out[addr] = ("d3d", 16, "D3DDevice_CreateVertexShader")
        elif lock_start.match(code) and lock_return in code and purge(addr) == 4:
            out[addr] = ("d3d", 4, "D3D::LockBuffer")
        elif draw_start.match(code) and draw_packet in code and purge(addr) == 4:
            out[addr] = ("d3d", 4, "D3DDevice_DrawVertices")
            regs[addr] = 0x120  # primitive on stack, first vertex in ECX, vertex count in EAX
        else:
            for name, pop, arg_regs, start, body in additional:
                if code.startswith(bytes.fromhex(start)) and bytes.fromhex(body) in code and purge(addr) == pop:
                    out[addr] = ("d3d", pop, name)
                    if arg_regs:
                        regs[addr] = arg_regs
                    break
    return out, regs


def xinput_close(ws, tsv, purge, have):
    """XInputClose is 12 bytes (`mov ecx,[esp+4]; call XID_fCloseDevice; ret 4`), too short for libmatch to name.
    Name it by its named destination: the translated body waits on USB hardware the host does not have, so a
    pad that goes away (a remote player leaving) would deadlock the game."""
    tsv, closers = pathlib.Path(tsv), set()
    if tsv.exists():
        closers = {int(f[0], 16) for f in (ln.split("\t") for ln in tsv.read_text(encoding="utf-8").splitlines()[1:])
                   if len(f) >= 6 and f[1].startswith("?XID_fCloseDevice@@")}
    out = {}
    # PAL v2 also links the fastcall helper itself (ECX device, plain ret).
    if 0x244B20 in closers and 0x244B20 in ws.starts and 0x244B20 not in have and purge(0x244B20) == 0:
        out[0x244B20] = ("xin_other", 0, "XID_fCloseDevice")
    for addr in ws.starts if closers else ():
        code = ws.buf[addr - ws.base:addr - ws.base + 12]
        if (addr not in have and len(code) == 12 and code[:5] == b"\x8b\x4c\x24\x04\xe8"
                and code[9:] == b"\xc2\x04\x00" and purge(addr) == 4
                and (addr + 9 + int.from_bytes(code[5:9], "little", signed=True)) & 0xFFFFFFFF in closers):
            out[addr] = ("xin_other", 4, "XInputClose")
    return out


def texture_state_slot(ws, cut):
    """Find the deferred texture-state table accessed by Xbox SDK inline setters."""
    for addr, (_, _, name) in cut.items():
        if name != "D3DDevice_SetTextureStageStateNotInline":
            continue
        code = ws.buf[addr - ws.base:ws.limit(addr) - ws.base]
        # Stage * 32 + state, followed by the indexed DWORD store. The
        # colour-op branch independently stores to the same table at index 12.
        index = re.search(rb"\xc1\xe1\x05.{0,20}\x89\x04\x8d(.{4})", code, re.S)
        color = re.search(rb"\xc1\xe2\x07\x89\x82(.{4})", code, re.S)
        if not index:
            # Register ABI: stage in ECX, index in EAX and value in EDX.
            index = re.search(rb"\xc1\xe1\x05.{0,20}\x89\x14\x8d(.{4})", code, re.S)
            color = re.search(rb"\xc1\xe1\x07.{0,12}\x89\x91(.{4})", code, re.S)
        if not index or not color:
            continue
        slot = int.from_bytes(index[1], "little")
        if int.from_bytes(color[1], "little") != slot + 12 * 4:
            continue
        section = ws.section(slot)
        if section and section["flags"] & 1 and slot + 4 * 32 * 4 <= section["va"] + section["vsize"]:
            return slot
    return 0


def misnamed_thunks(ws, tsv, cut, notes=None):
    """Drop cuts that call into D3DX. LTCG register thunks (push eax; push ecx; push edx; call X; ret) are the
    same bytes whatever X is, so libmatch can name a game's D3DXMatrixMultiply thunk as a D3D8 or DSOUND entry.
    D3D8, DSOUND and XAPI never call D3DX (it sits on top of them), so a cut whose direct call or jump lands on
    a D3DX-named function is game code and stays translated. Returns the dropped addresses."""
    from xbx86 import func
    tsv = pathlib.Path(tsv)
    if not tsv.exists():
        return []
    d3dx = {int(f[0], 16) for f in (line.split("\t") for line in tsv.read_text(encoding="utf-8").splitlines()[1:])
            if len(f) >= 6 and f[2].upper().startswith("D3DX")}
    dropped = []
    for addr in sorted(cut):
        for i in func.walk(ws, addr).insns.values():
            if i.mn in ("call", "jmp") and i.ops and i.ops[0][0] == "j" and i.ops[0][1] in d3dx:
                if notes is not None:
                    notes.append(f"dropped {addr:08x} {cut[addr][2]}: direct {i.mn} to D3DX at {i.ops[0][1]:08x}")
                dropped.append(addr)
                break
    for addr in dropped:
        cut.pop(addr)
    return dropped


def check_library_sections(ws, cut, arg_regs):
    """Check final names, including ambiguous wrappers. Relocation masking loses the callee's identity.
    Outside its library, require a decoded call or tail jump to a known entry there, with no conflicting edges."""
    from xbx86 import func
    expected = {"d3d": "D3D", "d3d_create": "D3D", "present": "D3D", "dsound": "DSOUND", "dsound_create": "DSOUND"}

    def belongs(a, library):
        s = ws.section(a)
        return s and s["name"].upper() == library and a - s["va"] < s["rawsize"]

    def rejection(addr, library):
        w = func.walk(ws, addr)
        if w.blockers or w.falls or w.jtails:
            return "incomplete body or split exit"
        if any(i.mn in ("call", "jmp") and i.ops[0][0] != "j" for i in w.insns.values()):
            return "indirect call or jump"
        # With fallthroughs and conditional tails excluded, tails are direct jumps out of the body.
        targets = w.calls | w.tails
        if not targets:
            return "no direct call or tail jump"
        for target in sorted(targets):
            if target not in ws.functions or not belongs(target, library):
                return f"target {target:08x} is not a known {library} entry"
        return None

    notes = []
    for addr in sorted(cut):
        role, _, name = cut[addr]
        library = expected.get(role)
        if library and not belongs(addr, library) and (why := rejection(addr, library)):
            notes.append(f"dropped {addr:08x} {name}: outside {library}, {why}")
            del cut[addr]
            arg_regs.pop(addr, None)
    return notes


def ambient_slot(ws):
    """Find the SDK's inline D3DRS_AMBIENT word via its scene-ambient upload."""
    # ECX receives packed RGB before writes of NV097_SET_SCENE_AMBIENT_COLOR,
    # SET_MATERIAL_EMISSION and SET_MATERIAL_ALPHA. Check the red extraction too.
    upload = re.compile(rb"\x8b\x0d(.{4}).{0,36}\xc7\x00\x10\x0a\x0c\x00"
                        rb"\xc7\x40\x10\xa8\x03\x0c\x00.{0,12}\xc7\x40\x20\xb4\x03\x04\x00"
                        rb".{0,12}\x8b\xe9\xc1\xed\x10", re.S)
    slots = set()
    for section in ws.sections:
        if section["name"].upper() != "D3D":
            continue
        start = section["va"] - ws.base
        for match in upload.finditer(ws.buf, start, start + section["vsize"]):
            slot = int.from_bytes(match[1], "little")
            data = ws.section(slot)
            if data and data["flags"] & 1 and slot % 4 == 0 and slot + 4 <= data["va"] + data["vsize"]:
                slots.add(slot)
    return slots.pop() if len(slots) == 1 else 0


def ram_only_helper(ws, addr, role, section):
    """Keep folded accessors and guest-heap allocation in translated code."""
    if role[0] != "d3d":
        return False
    off = addr - ws.base
    if section != "D3D":
        # The same MOV/RET can implement a title's virtual method or an SDK
        # bit cast. The D3D fallback returns zero and loses the argument.
        return (role[2].startswith(("D3D::CPatch::get", "D3D::CPatch::set"))
                or ws.buf.startswith((bytes.fromhex("8b442404c20400"), bytes.fromhex("8b4424048901c20400")), off))
    if role != ("d3d", 4, "D3DDevice_CreateIndexBuffer2"):
        return False
    # Header and indices share one heap block. Translate the allocator so
    # the SDK destructor sees the same heap and the same inline Data pointer.
    code = ws.buf[off:ws.limit(addr) - ws.base]
    return (code.startswith(bytes.fromhex("8b44240483c00c506a00e8"))
            and bytes.fromhex("8d480cc70001000101894804c20400") in code)


def sdk_leaf(ws, addr, section, have):
    """Leave static data initializers, synchronization and SDK wrappers in guest code.
    Match relocated instructions, never a title address. The actual device calls
    reached by stream thunks and the Swap wrapper still cross the host boundary."""
    # Some DSOUND archives also contain the software WMA decoder. Its
    # XMO, bitstream and transform functions operate on guest data. Two
    # floating-point helpers can be linked into .text outside WMADEC.
    role, _, name = have.get(addr, ("", 0, ""))
    if role == "dsound" and (section in ("WMADECXM", "WMADEC") or
                             name in ("WmaCreateDecoder", "WmaCreateDecoderEx",
                                      "prvAdaptTrigToSubframeConfig_XDS", "prvInverseQuantizeLowRate_XDS")):
        return True
    off = addr - ws.base
    code = ws.buf[off:off + 48]

    def target(i):
        return addr + i + 5 + int.from_bytes(code[i + 1:i + 5], "little", signed=True)

    def named(i, method):
        return have.get(target(i), ("", 0, ""))[2].endswith(method)

    if section == "DSOUND":
        if addr not in have:
            # The SDK registers its globals, selects 3D filters, and locks the device.
            if any(re.match(p, code, re.S) for p in (
                    rb"\xc7\x05.{8}\xc3", rb"\x33\xc0\xc2\x14\x00",
                    rb"\x83\x25.{4}\x00\xc7\x05.{8}\xc7\x05.{8}\xc3")):
                return True
            if re.match(rb"\x56\xe8.{4}\x83\x3d.{4}\x02\x0f\xb6\xf0\x76\x05\xe8.{4}\x85\xf6\x5e"
                        rb"\x74\x0b\x68.{4}\xff\x15.{4}\xc3", code, re.S) and named(1, "DirectSoundEnterCriticalSection@@YGHXZ"):
                return True
            if code.startswith(b"\xe9") and named(0, ("Stream::SetVolume", "Stream::Pause")):
                return True
            # A second translation may begin inside the repeated pushes.
            for n in (3, 4):
                if (code.startswith(b"\xff\x74\x24\x10" * n + b"\xe8") and
                        code[4*n+5:4*n+8] == b"\xc2\x10\x00" and named(4*n, "Stream::FlushEx")):
                    return True
        return (have.get(addr, ("", 0, ""))[2] == "?DirectSoundEnterCriticalSection@@YGHXZ" and
                re.match(rb"\x64\x0f\xb6\x05\x24\x00\x00\x00\x84\xc0\x74\x03\x33\xc0\xc3"
                         rb"\x68.{4}\xff\x15.{4}\x33\xc0\x40\xc3", code, re.S) is not None)
    if section == "D3D" and have.get(addr) == ("d3d", 0, "D3D::GetTableForCurrentAvInfo"):
        return code.startswith(bytes.fromhex("515153555657e8")) and code[11:18] == bytes.fromhex("8bc8bbff000000")
    if section == "D3D" and addr not in have:
        # XDK 4721 mode enumeration reads its own display tables. Keep the
        # adapter filters, format conversion and AV cache in translated code.
        if code.startswith(bytes.fromhex("83ec0853555657c744241000000000e8")) and named(15, "GetTableForCurrentAvInfo"):
            return True
        if code.startswith(bytes.fromhex("83ec088b4c241053558bc15683e003c1e9025789442414894c2420e8")) and named(27, "GetTableForCurrentAvInfo"):
            return True
        if re.match(rb"\x33\xc0\x39\x05(.{4})\x75\x0f\x68\1\x50\x6a\x06\x50\xff\x15.{4}\xa1\1\xc3", code, re.S):
            return True
        # The SDK's capability initializer and private-data list destructor
        # only access guest memory, including any IUnknown Release callback.
        if re.match(rb"\xa1.{4}\x8b\x0d.{4}\x8b\x15.{4}\xa3.{4}\xa1.{4}\xa3.{4}\xb8\x04\0\0\0\xa3.{4}\xa3", code, re.S):
            return ws.buf[off + 215:off + 216] == b"\xc3"
        if re.match(rb"\x55\x8b\x6c\x24\x08\x56\x8b\x35(.{4})\x85\xf6\x57\xbf\1\x74\x2a\x39\x6e\x04\x75\x1d"
                    rb"\x8b\x06\x89\x07\xf6\x46\x1c\x01", code, re.S):
            return True
        return re.match(rb"\xa1.{4}\x8b\x0d.{4}\x8b\x15.{4}\xa3.{4}\xa1.{4}\x89\x0d.{4}"
                        rb"\x89\x15.{4}\xa3.{4}\xc3", code, re.S) is not None
    # An address-blind InsertFence signature also matches push 0; call Swap; ret.
    return (have.get(addr) == ("d3d", 0, "D3DDevice_InsertFence") and code.startswith(b"\x6a\x00\xe8")
            and code[7:8] == b"\xc3" and named(2, "D3DDevice_Swap"))
