"""Install a locally built CIA into Azahar's virtual SD title dir, in place.

build_cia.ps1 (makerom) writes a TMD whose single content record is empty
(id=0, size=0, hash=0), so this installer reconstructs the record: it takes
the NCCH payload out of the CIA, names the .app by a fresh content id (first
8 hex of the payload's sha256), and patches the TMD record + hash.

Layout (measured on the dec03b..dec03h CIAs): cert 0xa00, ticket 0x350,
TMD 0xb34; content starts at 0x3900 ("NCCH" magic at 0x3a00, i.e. +0x100 into
the NCCH container). The TMD content record is the last 0x30 bytes of the TMD
(id u32 be, index u16, type u16, size u64, sha256 0x20).

Usage:  python tools/install_cia_sd.py <path.cia> [--sd <dir>] [--dry-run]
"""
import argparse
import hashlib
import os
import struct
import sys

SD_DEFAULT = os.path.join(
    os.environ.get("APPDATA", ""), "Azahar", "sdmc", "Nintendo 3DS",
    "00000000000000000000000000000000",
    "00000000000000000000000000000000", "title", "00040000", "0f0d5900",
    "content")
TMD_RECORD = 0xB04  # offset of the (single) content record inside the TMD


def fail(msg):
    sys.exit("install_cia_sd: " + msg)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cia")
    ap.add_argument("--sd", default=SD_DEFAULT)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    cia = open(args.cia, "rb").read()
    cert_sz, tik_sz, tmd_sz, meta_sz = struct.unpack_from("<IIII", cia, 8)
    content_sz = struct.unpack_from("<Q", cia, 0x18)[0]
    tmd_off = 0x2020 + cert_sz + tik_sz
    tmd = bytearray(cia[tmd_off:tmd_off + tmd_sz])
    if len(tmd) != tmd_sz:
        fail("CIA too small for TMD")
    content = cia[0x3900:0x3900 + content_sz]
    if len(content) != content_sz:
        fail("CIA too small for content (%d of %d bytes)"
             % (len(content), content_sz))
    if content[0x100:0x104] != b"NCCH":
        fail("no NCCH magic at content+0x100")
    sha = hashlib.sha256(content).digest()
    old_cid, old_idx, old_type, old_size = struct.unpack_from(
        ">IHHQ", tmd, TMD_RECORD)
    if old_size not in (0, content_sz):
        fail("TMD record size %d != content size %d" % (old_size, content_sz))
    cid = int.from_bytes(sha[:4], "big")  # fresh id from the payload hash

    struct.pack_into(">IHHQ", tmd, TMD_RECORD, cid, old_idx, old_type,
                     content_sz)
    tmd[TMD_RECORD + 0x10:TMD_RECORD + 0x30] = sha

    app_path = os.path.join(args.sd, "%08x.app" % cid)
    tmd_path = os.path.join(args.sd, "00000000.tmd")
    print("content id %08x, %d bytes, sha256 %s"
          % (cid, content_sz, sha.hex()))
    print("install to: %s" % app_path)
    if args.dry_run:
        return
    if not os.path.isdir(args.sd):
        fail("SD content dir missing: %s" % args.sd)
    # keep one previous .app beside the new one (harmless for Azahar, it only
    # reads the TMD-listed id), then replace the TMD last so a crash between
    # the two writes still leaves a consistent pair.
    with open(app_path, "wb") as f:
        f.write(content)
    with open(tmd_path, "wb") as f:
        f.write(bytes(tmd))
    # verify from disk
    r_app = hashlib.sha256(open(app_path, "rb").read()).digest()
    r_tmd = open(tmd_path, "rb").read()
    if r_app != sha or r_tmd[TMD_RECORD + 0x10:TMD_RECORD + 0x30] != sha:
        fail("post-install verification failed")
    print("verified: .app hash and TMD record hash match")


if __name__ == "__main__":
    main()
