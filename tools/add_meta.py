#!/usr/bin/env python3
"""
Append DuckDB's 512-byte extension metadata footer to a .so.

Layout (from duckdb/src/main/extension/extension_load.cpp ParseExtensionMetaData):
  The LAST 512 bytes of the file are read as 8 fields of 32 bytes each,
  but the fields are consumed in REVERSE order (std::reverse on the vector).

  So on disk the order is:
    field[7] field[6] field[5] field[4] field[3] field[2] field[1] field[0]
  where field[0] = magic "4" (32 bytes, NUL padded)

  field[0] = magic value          -> "4"
  field[1] = platform             -> e.g. "osx_arm64"
  field[2] = duckdb version / capi version
  field[3] = extension version
  field[4] = ABI type             -> "C_STRUCT" | "C_STRUCT_UNSTABLE" | "CPP"
  field[5..7] = unused

  After the 512 bytes of metadata there is a 256-byte signature area.
  Total FOOTER_SIZE = 512, SIGNATURE_SIZE = 256, so the metadata segment
  (which includes the signature) is exactly 512 bytes:
    8 * 32 = 256 bytes of fields + 256 bytes of signature = 512.

  Wait: FOOTER_SIZE=512 is the read size, and the signature is read from
  signature_offset = filesize - SIGNATURE_SIZE = filesize - 256.
  So the last 512 bytes = [8 x 32 bytes of fields][256 bytes signature].
"""
import sys, struct

FOOTER_SIZE = 512
SIGNATURE_SIZE = 256
MAGIC = "4"

def field(s: str) -> bytes:
    b = s.encode()
    if len(b) > 32:
        raise SystemExit(f"field too long: {s!r}")
    return b + b"\x00" * (32 - len(b))

def build_footer(platform: str, version_field: str, ext_version: str, abi_type: str) -> bytes:
    fields = [
        MAGIC,          # 0 magic
        platform,       # 1 platform
        version_field,  # 2 duckdb version or capi version
        ext_version,    # 3 extension version
        abi_type,       # 4 abi type
        "",             # 5
        "",             # 6
        "",             # 7
    ]
    meta = b"".join(field(f) for f in fields)
    # stored reversed: field[7] first ... field[0] last
    meta = b"".join(field(f) for f in reversed(fields))
    sig = b"\x00" * SIGNATURE_SIZE
    footer = meta + sig
    assert len(footer) == FOOTER_SIZE, len(footer)
    return footer

def main():
    if len(sys.argv) < 6:
        raise SystemExit(
            "usage: add_meta.py <file.so> <platform> <version_field> <ext_version> <abi_type>")
    path, platform, version_field, ext_version, abi_type = sys.argv[1:6]
    footer = build_footer(platform, version_field, ext_version, abi_type)
    with open(path, "ab") as f:
        f.write(footer)
    print(f"appended {len(footer)}-byte footer to {path}: platform={platform} "
          f"version_field={version_field} ext_version={ext_version} abi={abi_type}")

if __name__ == "__main__":
    main()
