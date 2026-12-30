"""Exact guest export traversal shared by import and build planning."""


def forward(value):
    """Resolve a PE forwarder spelling, preserving case of the exported name."""
    library, dot, symbol = value.rpartition('.')
    if (not dot or not library or not symbol or not value.isascii() or
            not all(c.isalnum() or c in '._-' for c in library) or
            library.startswith('.') or '..' in library):
        raise ValueError(f'invalid forwarder {value!r}')
    library = library.lower()
    if not library.endswith('.dll'):
        library += '.dll'
    if symbol.startswith('#'):
        if not symbol[1:].isdigit() or not 0 < int(symbol[1:]) <= 65535:
            raise ValueError(f'invalid forwarder ordinal {value!r}')
        symbol = int(symbol[1:])
    return library, symbol


def follow(modules, dll, symbol):
    chain = []
    while dll.lower() in modules:
        key = dll.lower(), symbol
        target = modules[key[0]].exports.get(symbol)
        if isinstance(target, int):
            break
        if target is None:
            raise ValueError(f'unresolved guest export {dll}!{symbol}')
        if key in chain or len(chain) >= 32:
            raise ValueError(f'cyclic or excessive forwarder chain at {key}')
        chain.append(key)
        dll, symbol = forward(target)
    return dll, symbol, chain
