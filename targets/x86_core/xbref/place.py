"""Where the judge puts its scratch region and stack for an image: one place for every image that leaves it free (all Xbox
images: 0x02000000 and 0x02F00000), else the first 16 MB boundary at least 16 MB past the image. The big-object region
holds structures larger than the scratch region; it repeats the scratch region's first bytes (machine.py, xb_runner.c)."""
SCRATCH, STACK_AT = 0x02000000, 0x00F00000  # the stack lies STACK_AT above the scratch region
BIG_AT, BIG_SIZE = 0x01000000, 0x00800000  # above the stack
REGION = BIG_AT + BIG_SIZE


def scratch(base, size):
    """The scratch base for an image of size bytes at base."""
    if base + size <= SCRATCH or base >= SCRATCH + REGION:
        return SCRATCH
    at = (base + size + 0x1FFFFFF) & ~0xFFFFFF
    assert at + REGION < 0x7FFE0000, "no room for the judge's memory above the image"
    return at
