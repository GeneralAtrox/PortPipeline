"""Import a copy of a simple, roaming XAPI save for the local port's virtual HDD.

For a leading 20-byte HMAC (optionally after a little-endian total size),
require a matching example from this port.
For a trailing HMAC on each record, specify the independently verified size.
No console material is read. The original donor's integrity is unknown.
"""
import argparse
import hmac
from pathlib import Path


def digest(payload):
    # xbp_kernel.c data_exports leaves the virtual XboxSignatureKey zero-filled.
    return hmac.digest(bytes(16), payload, "sha1")


def import_copy(source, output, *, example=None, record_size=None):
    donor = source.read_bytes()
    if record_size is not None:
        if example is not None or record_size <= 20 or not donor or len(donor) % record_size:
            raise ValueError("expected whole records with a trailing signature")
        records = (donor[i:i + record_size - 20] for i in range(0, len(donor), record_size))
        result = b"".join(data + digest(data) for data in records)
    else:
        local = example.read_bytes()
        if len(local) <= 20 or len(local) != len(donor):
            raise ValueError("expected the same fixed-size save layout as the local example")
        offset = 0
        if not hmac.compare_digest(local[:20], digest(local[20:])):
            if (len(local) <= 24 or int.from_bytes(local[:4], "little") != len(local)
                    or local[:4] != donor[:4]
                    or not hmac.compare_digest(local[4:24], digest(local[24:]))):
                raise ValueError("local example does not verify this leading signature layout")
            offset = 4
        payload = donor[offset + 20:]
        result = donor[:offset] + digest(payload) + payload
    with output.open("xb") as f:
        f.write(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--example", type=Path)
    mode.add_argument("--record-size", type=int, help="bytes per record including the 20-byte footer")
    args = parser.parse_args()
    import_copy(args.source, args.output, example=args.example, record_size=args.record_size)
