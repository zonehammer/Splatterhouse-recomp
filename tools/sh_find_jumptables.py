#!/usr/bin/env python3
# From mattfj10/splatterhouse-PC (MIT, Copyright (c) 2026 mattfj10), tools/find_jumptables.py.
# Input: the decrypted image (default.exe at 0x82000000); needs `pip install capstone`.
"""Recover PPC jump tables from the Splatterhouse Xbox 360 image.

XenonAnalyse misses them because Splatterhouse's (older MSVC) compiler emits the
same jump-table shapes but with reordered instructions (addi/rlwinm swapped) and
interleaved nops, defeating its rigid consecutive-opcode SearchMask. This tool
instead does a small register-dataflow reconstruction over a window before each
`bctr`, handling the four shapes XenonRecomp supports:

  ABSOLUTE    : lwzx target from a table of 32-bit code addresses
  COMPUTED    : lbzx byte offset, shifted, added to a code base
  BYTEOFFSET  : lbzx byte offset added to a code base
  SHORTOFFSET : lhzx 16-bit offset added to a code base

Emits a switch_tables.toml in the exact schema XenonRecomp's recompiler_config
consumes: [[switch]] with base (= the mtctr address it keys on), r (index
register), and labels[] (absolute case targets).

--overrides FILE applies hand-verified corrections for tables this heuristic gets
wrong or misses (recomp/switch_table_overrides.toml; tools/recompile.py passes it).
Without it the output is exactly the heuristic's.
"""
import bisect
import struct
import sys
from capstone import Cs, CS_ARCH_PPC, CS_MODE_32, CS_MODE_BIG_ENDIAN, CS_OP_REG, CS_OP_IMM

BASE = 0x82000000
# The primary .text ends at 0x82F65908, but the statically-linked RAD Bink
# library (and other late code) lives ABOVE it, 0x82F659xx..0x82F75xxx (135
# functions: BinkOpen/BinkDoFrame/the plane+DCT block decoder sub_82F6C918 etc).
# The original 0xD55908 range stopped at 0x82F65908 and missed every jump table
# in that region -- notably sub_82F6C918's 10-entry block-type table @0x82F6D418
# (the Bink decode inner loop), so the title logo movie never decoded. Extend the
# scan to 0x82F76000 to recover the Bink-region tables too.
TEXT_VA, TEXT_SZ = 0x82210000, 0xD66000
TEXT_HI = TEXT_VA + TEXT_SZ

img = open("work/default.exe", "rb").read()


def rd32(va): return struct.unpack_from(">I", img, va - BASE)[0]
def rd16(va): return struct.unpack_from(">H", img, va - BASE)[0]
def rd8(va):  return img[va - BASE]
def s16(x):   return x - 0x10000 if x & 0x8000 else x
def in_img(va, n=1): return BASE <= va and (va - BASE + n) <= len(img)


md = Cs(CS_ARCH_PPC, CS_MODE_32 | CS_MODE_BIG_ENDIAN)
md.detail = True
md.skipdata = True


def regnum(op):
    return op.reg if op.type == CS_OP_REG else None


def decode_window(bctr_va, n=24):
    start = bctr_va - n * 4
    return list(md.disasm(img[start - BASE: bctr_va - BASE + 4], start))


def analyze(bctr_va):
    """Return a switch-table dict for bctr_va, or None if not a static table."""
    ins = decode_window(bctr_va)
    if len(ins) < 4 or ins[-1].address != bctr_va:
        return None
    if ins[-2].mnemonic != "mtctr":
        return None
    mtctr_va = ins[-2].address

    # Forward symbolic pass: reg -> constant value (lis/li/addi/addis/ori/mr chains).
    reg = {}
    idx_load = None      # (index i in `ins`, elem_size, dst_reg, base_reg_val, idx_reg)
    shift = 0
    add_codebase = None  # code base for offset tables
    cmp_reg = None
    count = None
    default = 0

    vals_at = []         # snapshot reg map value used per instruction (parallel to ins)
    for k, x in enumerate(ins):
        if x.id == 0:            # skipdata pseudo-instruction
            continue
        m, ops = x.mnemonic, x.operands
        # capture control/data-flow facts BEFORE mutating reg for this insn
        if m in ("lbzx", "lhzx", "lwzx"):
            sz = {"lbzx": 1, "lhzx": 2, "lwzx": 4}[m]
            rA, rB = regnum(ops[1]), regnum(ops[2])
            baseval = idxreg = None
            if rA in reg and rB not in reg:
                baseval, idxreg = reg[rA], rB
            elif rB in reg and rA not in reg:
                baseval, idxreg = reg[rB], rA
            elif rA in reg:                      # both const-ish: prefer rA as base
                baseval, idxreg = reg[rA], rB
            if baseval is not None:
                idx_load = (k, sz, regnum(ops[0]), baseval, idxreg)
        elif m == "add":
            rA, rB = regnum(ops[1]), regnum(ops[2])
            # code base = the const operand of the add that feeds mtctr
            if rA in reg:
                add_codebase = reg[rA]
            elif rB in reg:
                add_codebase = reg[rB]
        elif m in ("slwi", "rlwinm") and idx_load is not None:
            # a shift applied to the loaded offset -> COMPUTED shift
            if regnum(ops[1]) == idx_load[2]:
                shift = ops[2].imm if m == "slwi" else ops[2].imm
        elif m in ("cmplwi", "cmpwi"):
            ridx = ops[1] if len(ops) == 3 else ops[0]
            rname = x.reg_name(regnum(ridx)) or ""
            cmp_reg = int(rname[1:]) if rname.startswith("r") else None
            count = (ops[-1].imm & 0xFFFFFFFF) + 1
        elif m in ("bgt", "bge", "ble", "blt") and len(ops) >= 2 and ops[1].type == CS_OP_IMM:
            default = ops[1].imm

        # now update reg map with this instruction's effect
        d = regnum(ops[0]) if ops else None
        if m == "lis":
            reg[d] = (ops[1].imm & 0xFFFF) << 16
        elif m == "li":
            reg[d] = ops[1].imm
        elif m in ("addi", "addic") and regnum(ops[1]) in reg:
            reg[d] = (reg[regnum(ops[1])] + s16(ops[2].imm & 0xFFFF)) & 0xFFFFFFFF
        elif m == "addis" and regnum(ops[1]) in reg:
            reg[d] = (reg[regnum(ops[1])] + ((ops[2].imm & 0xFFFF) << 16)) & 0xFFFFFFFF
        elif m in ("ori", "oris") and regnum(ops[1]) in reg:
            v = ops[2].imm & 0xFFFF
            reg[d] = reg[regnum(ops[1])] | (v << (16 if m == "oris" else 0))
        elif m == "mr" and regnum(ops[1]) in reg:
            reg[d] = reg[regnum(ops[1])]
        elif m == "nop":
            pass
        elif d is not None:
            reg.pop(d, None)     # unknown write invalidates

    if idx_load is None or count is None:
        return None
    _, sz, dst, table_base, idxreg = idx_load
    if cmp_reg is not None:
        r = cmp_reg
    else:
        rn = md.reg_name(idxreg) or "" if idxreg is not None else ""
        r = int(rn[1:]) if rn.startswith("r") else None
    if r is None:
        return None

    if count <= 0 or count > 4096 or not in_img(table_base, count * sz):
        return None
    labels = []
    if sz == 4:
        for i in range(count):
            labels.append(rd32(table_base + 4 * i))
    else:
        if add_codebase is None:
            return None
        rdN = rd8 if sz == 1 else rd16
        for i in range(count):
            labels.append((add_codebase + (rdN(table_base + sz * i) << shift)) & 0xFFFFFFFF)

    if not labels:
        return None
    in_range = sum(1 for L in labels if TEXT_VA <= L < TEXT_HI)
    if in_range < len(labels) * 0.9:        # reject bad reconstructions
        return None
    return {"base": mtctr_va, "r": r, "default": default & 0xFFFFFFFF,
            "labels": labels, "table": table_base, "type": sz}


def find_bctr():
    code = img[TEXT_VA - BASE: TEXT_VA - BASE + TEXT_SZ]
    return [TEXT_VA + o for o in range(0, len(code) - 3, 4)
            if code[o:o + 4] == b"\x4e\x80\x04\x20"]


OVERRIDE_KINDS = ("delete", "replace", "add")
# keys allowed per entry; anything else (e.g. a misspelled `tabel`) is an error, never ignored
OVERRIDE_KEYS = {
    "delete": {"base"},
    "replace": {"base", "r", "labels", "default", "table", "elsz", "codebase", "shift",
                "bound_at", "unbounded"},
}
OVERRIDE_KEYS["add"] = OVERRIDE_KEYS["replace"]


def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def load_overrides(path):
    """Parse a switch-table override file (see recomp/switch_table_overrides.toml)."""
    import tomllib
    try:
        with open(path, "rb") as f:
            doc = tomllib.load(f)
    except (OSError, UnicodeDecodeError, tomllib.TOMLDecodeError) as ex:
        sys.exit(f"{path}: cannot read override file: {ex}")
    unknown = set(doc) - set(OVERRIDE_KINDS)
    if unknown:
        sys.exit(f"{path}: unknown section(s) {sorted(unknown)} (expected delete/replace/add)")
    for kind in OVERRIDE_KINDS:
        v = doc.get(kind, [])
        if not isinstance(v, list) or not all(isinstance(e, dict) for e in v):
            sys.exit(f"{path}: '{kind}' must be an array of tables, written [[{kind}]] "
                     f"(one block per entry), not [{kind}] or a plain value")
        for e in v:
            b = e.get("base")
            where = f"{path}: [[{kind}]] base=" + (_fmt_addr(b) if b is not None else "?")
            bad = set(e) - OVERRIDE_KEYS[kind]
            if bad:
                sys.exit(f"{where}: unknown key(s) {sorted(bad)} "
                         f"(allowed: {sorted(OVERRIDE_KEYS[kind])})")
            if not _is_int(b) or b < 0:
                sys.exit(f"{where}: 'base' missing or not a non-negative integer")
    return doc


def _pdata_extents():
    """The game's own function table: sorted (start, length) pairs from the PE `.pdata`
    section (FunctionLength = bits 8..29 of the second word, in instructions)."""
    e = struct.unpack_from("<I", img, 0x3C)[0]
    nsec = struct.unpack_from("<H", img, e + 6)[0]
    sh = e + 24 + struct.unpack_from("<H", img, e + 20)[0]
    for i in range(nsec):
        if img[sh + 40 * i: sh + 40 * i + 8].rstrip(b"\0") == b".pdata":
            vsz, rva = struct.unpack_from("<II", img, sh + 40 * i + 8)
            ents = ((rd32(BASE + rva + 8 * j), ((rd32(BASE + rva + 8 * j + 4) >> 8) & 0x3FFFFF) * 4)
                    for j in range(vsz // 8))
            return sorted((b, n) for b, n in ents if b)
    sys.exit("work/default.exe: no .pdata section")


_PDATA = []          # (start, length), filled on first use
_PDATA_STARTS = []
GAP_BOUND_REACH = 0x1000   # max bound_at<->base distance when the dispatch is in a .pdata gap


def _containing_function(a):
    """('fn', start, end) for the .pdata function containing `a`, else ('gap', lo, hi) for the
    .pdata gap it lies in (code with no unwind data: leaf functions, possibly several)."""
    if not _PDATA:
        _PDATA[:] = _pdata_extents()
        _PDATA_STARTS[:] = [b for b, _ in _PDATA]
    i = bisect.bisect_right(_PDATA_STARTS, a) - 1
    if i >= 0 and a < _PDATA[i][0] + _PDATA[i][1]:
        return ("fn", _PDATA[i][0], _PDATA[i][0] + _PDATA[i][1])
    lo = _PDATA[i][0] + _PDATA[i][1] if i >= 0 else TEXT_VA
    hi = _PDATA[i + 1][0] if i + 1 < len(_PDATA) else TEXT_HI
    return ("gap", lo, hi)


def _cr_and_flow_neutral(v, crf):
    """True only for instructions that provably neither write CR field `crf` nor change
    control flow. A whitelist BY PRIMARY OPCODE: any opcode not listed (VMX/VMX128, traps,
    sc, op-19 CR-logical ops/mcrf/isync, andi./andis./addic.) counts as a possible writer,
    and so does any record-form `.` instruction on any field (incl. stwcx./stdcx.).
    Within the Rc=0 forms of ops 31/59/63, however, it is a BLACKLIST over the extended
    opcode: every xo not named below (cmp/cmpl on crF, tw, td, mtcrf/mtocrf, mcrxr;
    fcmpu/fcmpo/mcrfs on crF) is accepted, reserved/illegal xo values included. That is
    sound for Xenon code (0 unsound results over every word of .text+BINK, SESSION-104
    review 3). CR writers it would miss are all post-Xenon ISA (>=2.05): op-31
    cmprb/cmpeqb/mcrxrx/tcheck and op-59/63 ftdiv/ftsqrt and the DFP compares/tests
    dcmp*/dtst* (and quad forms); 0 Rc=0 encodings of any of them occur in .text+BINK."""
    op = v >> 26
    bf = (v >> 23) & 7
    if op in (7, 8, 12, 14, 15, 24, 25, 26, 27):    # mulli subfic addic addi addis ori oris xori xoris
        return True
    if 32 <= op <= 55 or op in (58, 62):              # D/DS-form integer and FP loads/stores
        return True
    if op in (10, 11):                                # cmpli / cmpi: harmless only on another field
        return bf != crf
    if op in (20, 21, 23, 30):                        # rlwimi/rlwinm/rlwnm/rld*: Rc=1 writes cr0
        return not (v & 1)
    if op == 31:
        xo = (v >> 1) & 0x3FF
        if v & 1:                                     # record form (cr0), stwcx./stdcx.
            return False
        if xo in (0, 32):                             # cmp / cmpl
            return bf != crf
        return xo not in (4, 68, 144, 512)            # blacklist: tw, td, mtcrf/mtocrf, mcrxr
    if op in (59, 63):                                # FP arithmetic: Rc=1 writes cr1
        if v & 1:
            return False
        if op == 63 and (v >> 1) & 0x3FF in (0, 32, 64):   # fcmpu / fcmpo / mcrfs
            return bf != crf
        return True
    return False


def _gt_branch_follows(a, crf, window=8):
    """True if a conditional branch on crF's gt bit (bgt/ble, incl. to lr/ctr, not the
    linking forms) follows the compare at `a` within `window` instructions, with nothing in
    between that could rewrite crF or leave the straight-line path (see _cr_and_flow_neutral;
    any other branch, including b/bl and conditional branches on other bits, rejects)."""
    for k in range(1, window + 1):
        v = rd32(a + 4 * k)
        op, xo = v >> 26, (v >> 1) & 0x3FF
        if op == 16 or (op == 19 and xo in (16, 528)):          # bc / bclr / bcctr
            bo, bi = (v >> 21) & 31, (v >> 16) & 31
            return (bo & 0x14) == 0x04 and bi == 4 * crf + 1 and not (v & 1)
        if op == 18 or not _cr_and_flow_neutral(v, crf):          # b/bl, or a possible crF writer
            return False
    return False


def _fmt_addr(a):
    if _is_int(a):
        return f"0x{a:X}" if a >= 0 else f"{a} (negative)"
    return repr(a)


def check_bound(where, r, n_labels, bound_at, base):
    """Require `bound_at` to be `cmplwi crF, r<r>, <n_labels-1>` followed (within 8
    instructions, straight-line, before anything could rewrite crF) by a conditional branch
    on crF's gt bit (bgt -> default, or ble -> dispatch), in the same function as the
    dispatch at `base`. This ties the label COUNT to the game's own code (a table
    self-check alone accepts any prefix of the real table). It is a static shape check,
    not a proof that the compare dominates the dispatch: that is verified by hand."""
    if not bound_at:
        sys.exit(f"{where}: bound_at is empty")
    if n_labels - 1 > 0xFFFF:
        sys.exit(f"{where}: {n_labels} labels cannot be bounded by a 16-bit cmplwi immediate")
    home = _containing_function(base)
    for a in bound_at:
        if not _is_int(a) or a % 4 or not (TEXT_VA <= a < TEXT_HI):
            sys.exit(f"{where}: bound_at {_fmt_addr(a)} is not an aligned code address "
                     f"in 0x{TEXT_VA:X}..0x{TEXT_HI:X}")
        # locality: the compare must be in the dispatch's own function. `.pdata` is the
        # game's function table, so inside an extent that is exact; a `.pdata` gap can hold
        # several leaf functions, so there the distance is bounded as well.
        if _containing_function(a) != home:
            kind, lo, hi = home
            sys.exit(f"{where}: bound_at 0x{a:X} is not in the dispatch's own function "
                     f"({'.pdata function' if kind == 'fn' else '.pdata gap'} 0x{lo:X}..0x{hi:X})")
        if home[0] == "gap" and abs(a - base) > GAP_BOUND_REACH:
            sys.exit(f"{where}: bound_at 0x{a:X} is 0x{abs(a - base):X} bytes from the dispatch "
                     f"(limit 0x{GAP_BOUND_REACH:X} in a .pdata gap, which can hold several functions)")
        w = rd32(a)
        # cmpli (primary opcode 10) with L=0 == cmplwi; IBM bit numbering:
        #   0-5 opcode | 6-8 BF (crF) | 9 reserved | 10 L | 11-15 RA | 16-31 UI
        if (w >> 26) != 10 or (w >> 21) & 1 or (w >> 22) & 1:
            sys.exit(f"{where}: bound_at 0x{a:X} is not a cmplwi (word 0x{w:08X})")
        crf, ra, ui = (w >> 23) & 7, (w >> 16) & 31, w & 0xFFFF
        if ra != r:
            sys.exit(f"{where}: bound_at 0x{a:X} compares r{ra}, but the entry dispatches on r{r}")
        if ui != n_labels - 1:
            sys.exit(f"{where}: bound_at 0x{a:X} is `cmplwi cr{crf},r{ra},{ui}` -> {ui + 1} cases, "
                     f"but the entry lists {n_labels} labels (label count must equal the bound + 1)")
        if not _gt_branch_follows(a, crf):
            sys.exit(f"{where}: no bgt/ble on cr{crf} follows the cmplwi at 0x{a:X} within 8 "
                     f"instructions with nothing in between that could rewrite cr{crf} or branch")


def check_override_entry(path, kind, e):
    """Validate one replace/add entry against the image; return it as a finder table dict."""
    base = e["base"]
    where = f"{path}: [[{kind}]] base=0x{base:X}"
    for k in ("r", "labels"):
        if k not in e:
            sys.exit(f"{where}: missing '{k}'")
    r = e["r"]
    if not _is_int(r) or not 0 <= r <= 31:
        sys.exit(f"{where}: r = {r!r} is not a GPR number 0..31")
    labels = e["labels"]
    if not isinstance(labels, list) or not all(_is_int(L) for L in labels):
        sys.exit(f"{where}: labels must be a list of integer addresses")
    labels = list(labels)
    if not labels:
        sys.exit(f"{where}: empty labels")
    bad = [L for L in labels if not (TEXT_VA <= L < TEXT_HI) or L % 4]
    if bad:
        sys.exit(f"{where}: labels outside code / misaligned: {[hex(L) for L in bad]}")
    # label COUNT: tied to the game's own bound check(s), or explicitly declared unbounded
    bound_at = e.get("bound_at")
    unbounded = e.get("unbounded", False)
    if not isinstance(unbounded, bool):
        sys.exit(f"{where}: unbounded must be true or false")
    if bound_at is not None and unbounded:
        sys.exit(f"{where}: give either bound_at or unbounded = true, not both")
    if bound_at is None and not unbounded:
        sys.exit(f"{where}: missing 'bound_at' (address(es) of the `cmplwi` bound check(s) that "
                 f"fix the label count); if the dispatch genuinely has no bound check, say "
                 f"so with `unbounded = true`")
    if bound_at is not None:
        check_bound(where, r, len(labels), bound_at if isinstance(bound_at, list) else [bound_at], base)
    for k in ("elsz", "codebase", "shift"):
        if k in e and "table" not in e:
            sys.exit(f"{where}: '{k}' is only meaningful together with 'table'")
    for k in ("table", "elsz", "codebase", "shift", "default"):
        if k in e and not _is_int(e[k]):
            sys.exit(f"{where}: '{k}' must be an integer")
    if not 0 <= e.get("shift", 0) <= 31:
        sys.exit(f"{where}: shift = {e['shift']} is not 0..31")
    sz = e.get("elsz", 4)
    if "table" in e:
        # self-check: re-read the table from the image and require the listed labels.
        tbl, cb, sh = e["table"], e.get("codebase"), e.get("shift", 0)
        if sz not in (1, 2, 4) or (sz != 4 and cb is None):
            sys.exit(f"{where}: elsz must be 1/2/4 and 1/2-byte tables need 'codebase'")
        if not in_img(tbl, len(labels) * sz):
            sys.exit(f"{where}: table {_fmt_addr(tbl)} is outside the image")
        if sz == 4:
            got = [rd32(tbl + 4 * i) for i in range(len(labels))]
        else:
            rdN = rd8 if sz == 1 else rd16
            got = [(cb + (rdN(tbl + sz * i) << sh)) & 0xFFFFFFFF for i in range(len(labels))]
        if got != labels:
            sys.exit(f"{where}: labels do not match table 0x{tbl:X} in the image")
    return {"base": base, "r": r, "default": e.get("default", 0) & 0xFFFFFFFF,
            "labels": labels, "table": e.get("table"), "type": sz, "override": kind}


def apply_overrides(tables, path):
    """Apply delete/replace/add-by-base overrides to the finder's tables, strictly: an
    override that no longer matches the finder's output is an error, not a silent no-op."""
    doc = load_overrides(path)
    by_base = {t["base"]: t for t in tables}
    counts = {}
    seen = set()
    for kind in OVERRIDE_KINDS:
        for e in doc.get(kind, []):
            base = e["base"]
            if base in seen:
                sys.exit(f"{path}: base=0x{base:X} overridden more than once")
            seen.add(base)
            # base must be the mtctr immediately before a bctr (how XenonRecomp keys a switch)
            if not in_img(base, 8) or (rd32(base) & 0xFC1FFFFF) != 0x7C0903A6 or rd32(base + 4) != 0x4E800420:
                sys.exit(f"{path}: [[{kind}]] base=0x{base:X} is not `mtctr; bctr`")
            present = base in by_base
            if kind in ("delete", "replace") and not present:
                sys.exit(f"{path}: [[{kind}]] base=0x{base:X}: the finder produced no entry there (stale override?)")
            if kind == "add" and present:
                sys.exit(f"{path}: [[add]] base=0x{base:X}: the finder already has an entry (use [[replace]])")
            if kind == "delete":
                del by_base[base]
            else:
                by_base[base] = check_override_entry(path, kind, e)
            counts[kind] = counts.get(kind, 0) + 1
    return list(by_base.values()), counts


def main(out="work/jumptables/switch_tables.toml", overrides=None):
    tables = []
    for b in find_bctr():
        t = analyze(b)
        if t:
            tables.append(t)
    counts = None
    if overrides:
        tables, counts = apply_overrides(tables, overrides)

    lines = ["# Generated by tools/find_jumptables.py (Splatterhouse jump-table recovery)"]
    if overrides:
        lines.append(f"# with overrides from {overrides}")
    for t in sorted(tables, key=lambda x: x["base"]):
        lines.append("[[switch]]")
        lines.append(f"base = 0x{t['base']:X}")
        lines.append(f"r = {t['r']}")
        lines.append(f"default = 0x{t['default']:X}")
        lines.append("labels = [")
        for L in t["labels"]:
            lines.append(f"    0x{L:X},")
        lines.append("]")
        lines.append("")
    open(out, "w").write("\n".join(lines) + "\n")

    types = {1: "byte/computed", 2: "short", 4: "absolute"}
    from collections import Counter
    c = Counter(types[t["type"]] for t in tables)
    print(f"recovered {len(tables)} jump tables -> {out}")
    print("  by element size:", dict(c))
    tot = sum(len(t["labels"]) for t in tables)
    print(f"  total case labels: {tot}")
    if overrides:
        print(f"  overrides applied from {overrides}: {counts}")
    return tables


if __name__ == "__main__":
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out", nargs="?", default="work/jumptables/switch_tables.toml")
    ap.add_argument("--overrides", metavar="FILE",
                    help="hand-verified delete/replace/add-by-base corrections "
                         "(e.g. recomp/switch_table_overrides.toml)")
    a = ap.parse_args()
    main(a.out, a.overrides)
