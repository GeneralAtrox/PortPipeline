# Origin

The PlayStation 2 translator was written for this target. Its code is in [`eetranslate`](../eetranslate) and is called
through [`translate.py`](../translate.py). For the plain MIPS III instructions, delay slots and register tracking it
uses the N64 target's `targets/n64_mips/translator/mipstranslate` modules unchanged; what the R5900 adds or does
differently (128-bit registers, multimedia instructions, the second multiplier, the console's floats, VU0) is its own.
The reference interpreter in [`eeref`](../eeref) shares nothing with it.

Nothing here comes from a decompilation project, a game or an SDK.
