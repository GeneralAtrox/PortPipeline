"""Instruction start and interior marks allocated only for visited RVA pages."""


class SparseMarks:
    PAGE = 65536

    def __init__(self):
        self.pages = {}

    def __getitem__(self, key):
        if isinstance(key, int):
            page, offset = divmod(key, self.PAGE)
            block = self.pages.get(page)
            return block[offset] if block else 0
        page, offset = divmod(key.start, self.PAGE)
        n = key.stop-key.start
        if offset+n > self.PAGE:
            return bytes(self[k] for k in range(key.start, key.stop))
        block = self.pages.get(page)
        return block[offset:offset+n] if block else bytes(n)

    def __setitem__(self, key, data):
        page, offset = divmod(key.start, self.PAGE)
        while data:
            if page not in self.pages:
                self.pages[page] = bytearray(self.PAGE)
            n = min(len(data), self.PAGE-offset)
            self.pages[page][offset:offset+n] = data[:n]
            page, offset, data = page+1, 0, data[n:]
