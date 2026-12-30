"""Conservative normal-return proofs for bounded, handler-free x64 wrappers."""
from bisect import bisect_right
from iced_x86 import InstructionInfoFactory, OpAccess
from x64.decode import Decoder, Flow, K, R, Reg, name


VOLATILE = {R.RAX, R.RCX, R.RDX, R.R8, R.R9, R.R10, R.R11}
WRITES = {OpAccess.WRITE, OpAccess.COND_WRITE, OpAccess.READ_WRITE, OpAccess.READ_COND_WRITE}


def writes(info, i, reg):
    if i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL) and reg in VOLATILE:
        return True
    return any(u.access in WRITES and Reg.full_register(u.register) == reg
               for u in info.info(i).used_registers())


def terminal_import(dll, symbol):
    dll = dll.lower()
    if dll in ('kernel32.dll', 'kernelbase.dll', 'api-ms-win-core-errorhandling-l1-1-0.dll',
               'api-ms-win-core-processthreads-l1-1-0.dll'):
        # TerminateProcess can fail or terminate a different process.
        return symbol in ('RaiseException', 'ExitProcess', 'ExitThread', 'FatalExit')
    if dll in ('msvcrt.dll', 'ucrtbase.dll', 'vcruntime140.dll', 'vcruntime140_1.dll',
               'api-ms-win-crt-runtime-l1-1-0.dll'):
        return symbol in ('abort', 'exit', '_exit', '_Exit', 'quick_exit', '_CxxThrowException',
                          'terminate', '_invoke_watson')
    return False


class NoReturn:
    def __init__(self, pe):
        self.pe = pe
        self.imports = {pe.base+r: n for dll, n, r in pe.imports if terminal_import(dll, n)}
        self.cache = {}
        self.active = set()
        self.info = InstructionInfoFactory()

    def imported(self, i):
        if i.is_ip_rel_memory_operand and i.memory_segment not in (R.GS, R.FS):
            return self.imports.get(i.memory_displacement)

    def stops(self, i, entry):
        if i.flow_control == Flow.CALL:
            return self.prove(i.near_branch_target)
        symbol = self.imported(i)
        if symbol == 'RaiseException':
            # The flag must hold on every path to this site, even if some
            # incoming edges have not been visited by discovery yet.
            return i.ip in self.prove(entry)
        return bool(symbol)

    def prove(self, entry):
        """Nonempty set of terminal sites, or no proof. Never assume recursion exits."""
        if entry in self.cache:
            return self.cache[entry]
        if entry in self.active or len(self.active) >= 8:
            return ()
        self.active.add(entry)
        try:
            sites = self._paths(entry)
        finally:
            self.active.remove(entry)
        self.cache[entry] = sites or ()
        return self.cache[entry]

    def _paths(self, entry):
        pe = self.pe
        rva = entry-pe.base
        u = pe.unwind.get(rva)
        if not pe.executable(entry) or pe.landings.get(rva) or (u and (u.flags or u.end-rva > 512)):
            return
        j = bisect_right(pe.starts, rva)
        if not u and j and rva < pe.unwind[pe.starts[j-1]].end:
            return
        # Unwind-less leaf thunks are bounded too. Crossing into another
        # runtime function without an explicit transfer is never evidence.
        end = pe.base+u.end if u else entry+256
        if not u and j < len(pe.starts):
            end = min(end, pe.base+pe.starts[j])
        buf = pe.buf[rva:end-pe.base]
        if not any(op in buf for op in (b'\xe8', b'\xe9', b'\xff', b'\xcd\x29')):
            return
        pending, seen, sites = [(entry, False)], set(), set()
        while pending:
            pc, flag = pending.pop()
            decoder = Decoder(64, buf[pc-entry:], ip=pc)
            while (pc, flag) not in seen:
                if len(seen) >= 128 or not entry <= pc < end or not decoder.can_decode:
                    return
                seen.add((pc, flag))
                i = decoder.decode()
                if i.is_invalid or not pe.executable(i.next_ip-1):
                    return
                flow = i.flow_control
                if flow == Flow.CALL:
                    if self.prove(i.near_branch_target):
                        sites.add(pc)
                        break
                    flag = False
                elif flow in (Flow.INDIRECT_CALL, Flow.INDIRECT_BRANCH):
                    symbol = self.imported(i)
                    if symbol and (symbol != 'RaiseException' or flag):
                        sites.add(pc)
                        break
                    if flow == Flow.INDIRECT_BRANCH or symbol == 'RaiseException':
                        return
                    flag = False
                elif flow in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH):
                    t = i.near_branch_target
                    if entry <= t < end:
                        pending.append((t, flag))
                    elif self.prove(t):
                        sites.add(pc)
                    else:
                        return
                    if flow == Flow.UNCONDITIONAL_BRANCH:
                        break
                elif name(i) == 'int' and i.immediate8 == 0x29:
                    sites.add(pc)
                    break
                elif flow != Flow.NEXT:
                    return
                elif (name(i) == 'mov' and i.op0_register in (R.EDX, R.RDX)
                      and K.IMMEDIATE8 <= i.op1_kind <= K.IMMEDIATE32TO64):
                    flag = bool(i.immediate(1) & 1)
                elif flag and writes(self.info, i, R.RDX):
                    flag = False
                pc = i.next_ip
        return sites
