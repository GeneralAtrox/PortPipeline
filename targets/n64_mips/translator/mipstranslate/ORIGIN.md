# mipstranslate

Original MIT implementation for DecompPipeline. The decoder maps raw words
to typed instruction fields. The control-flow pass preserves direct entries
into delay slots. Emission uses the target's C register and memory contract.
No instruction decoder is linked into the produced code.

See [target provenance](../ORIGIN.md) for the interpreter and language boundary.
