"""Guest memory of one judged run. Bytes nobody set are made up from the vector's seed, once, and reported as inputs."""

RAM = 0x02000000
LOWEST = 0x00100000          # below this is the kernel's: a game pointer there is a wrong pointer
SCRATCH, SCRATCH_SIZE = 0x70000000, 0x4000
M64 = (1 << 64) - 1


class Fault(Exception):
    """This input makes the original fault (or leaves the model); the input is not a valid vector."""

    def __init__(self, why, address=None):
        super().__init__(why if address is None else f"{why} at {address:08x}")
        self.why, self.address = why, address


def mix(seed, x):
    x = (x * 0x9e3779b97f4a7c15 + seed) & M64
    x = ((x ^ x >> 30) * 0xbf58476d1ce4e5b9) & M64
    x = ((x ^ x >> 27) * 0x94d049bb133111eb) & M64
    return x ^ x >> 31


def plain_word(seed, address):
    """An invented word: mostly small counts, zero and ordinary floats, sometimes anything."""
    x = mix(seed, address)
    kind, x = x & 15, x >> 8
    if kind < 3:
        return 0
    if kind < 9:
        return x % 9
    if kind < 13:
        return (x & 0x807fffff) | (118 + (x >> 32) % 20) << 23
    if kind < 14:
        return -(x % 200) & 0xffffffff
    return x & 0xffffffff


class Memory:
    def __init__(self, image=None, seed=0, code=(0, 0), preset=None, vary=False):
        self.image, self.seed, self.code = image, seed, code
        self.now = dict(preset or {})     # every byte known so far
        self.initial = {}                 # bytes read before any write, that the runner must be given
        self.preset = preset or {}
        self.writes = {}
        self.vary = vary                  # make up half of the program's own data words as well
        self.trace = []
        self.device_reads = []

    def locate(self, address):
        """The one address of a byte: RAM's uncached and kernel windows are the same RAM."""
        top = address >> 28
        if address >> 14 == SCRATCH >> 14:
            return address
        low = address & 0x1fffffff
        if top in (0, 1, 2, 3, 8, 9, 10, 11):
            if low < RAM:
                if low < LOWEST:
                    raise Fault("low address", address)
                return low
            if 0x10000000 <= low < 0x14000000 and top not in (2, 3):
                return low
        raise Fault("unmapped address", address)

    def fetch_byte(self, a):
        value = self.now.get(a)
        if value is None:
            value = self.image.byte(a) if self.image else None
            if value is None or self.vary and mix(self.seed + 1, a & ~3) & 1 and not self.points(a & ~3):
                value = plain_word(self.seed, a & ~3) >> 8*(a & 3) & 255
            self.now[a] = self.initial[a] = value
        elif a in self.preset and a not in self.writes:
            self.initial[a] = value
        return value

    def points(self, a):
        """The program's word at a is an address in the program, such as a jump table's: never made up."""
        word = bytes(self.image.byte(a + i) or 0 for i in range(4))
        return self.image.find(int.from_bytes(word, "little")) is not None

    def device_value(self, size):
        """A register read gives zero, all ones, then a made-up value, in turn, so either way of polling ends."""
        k = len(self.device_reads)
        full = (1 << 8*size) - 1
        if k % 3 < 2:
            return full * (k % 3)
        return (mix(self.seed, k) | mix(self.seed, k + 1) << 64) & full

    def load(self, address, size):
        if address % size:
            raise Fault("unaligned load", address)
        a = self.locate(address)
        if self.code[0] <= a < self.code[1]:
            raise Fault("reads its own code", address)
        if 0x10000000 <= a < SCRATCH:
            value = self.device_value(size)
            self.device_reads.append(value)
            self.trace += [0, a, size, value & M64, value >> 64]
            return value
        return int.from_bytes(bytes([self.fetch_byte(a+i) for i in range(size)]), "little")

    def store(self, address, size, value):
        if address % size:
            raise Fault("unaligned store", address)
        a = self.locate(address)
        if self.code[0] <= a < self.code[1]:
            raise Fault("writes its own code", address)
        value &= (1 << 8*size) - 1
        if 0x10000000 <= a < SCRATCH:
            self.trace += [1, a, size, value & M64, value >> 64]
            return
        for i, byte in enumerate(value.to_bytes(size, "little")):
            self.now[a+i] = self.writes[a+i] = byte
