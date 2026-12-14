"""Integer ABI locations and big endian guest field access for readable drafts."""


def argument(index, abi="o32"):
    count, stride, home = {"o32":(4,4,16),"n32":(8,8,0)}[abi]
    if index < count:
        return f"c->r[{index+4}]"
    return f"rd(c,(u32)c->r[29]+{home+(index-count)*stride}u,{stride})"


def prototype(addr, count, abi="o32", floating=()):
    scalar = {"o32":"int32_t","n32":"int64_t"}[abi]
    types = ["float" if i in floating else scalar for i in range(count)]
    params = ", ".join(f"{typ} a{i}" for i,typ in enumerate(types))
    return f"{scalar} fn_{addr}({params or 'void'})"


def field(pointer, offset, width):
    if width not in (1,2,4,8):
        raise ValueError("invalid field width")
    return f"rd(c,(u32)({pointer})+{offset}u,{width})"
