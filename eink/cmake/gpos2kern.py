#!/usr/bin/env python3
"""Rewrite a font's kerning from its "GPOS" table into an old "kern" table.

usage: gpos2kern.py INPUT.ttf OUTPUT.ttf

libschrift reads only "kern", and most fonts have only "GPOS". This handles
plain pair adjustment, which is where fonts keep the kerning of Latin letters.
It then drops the layout tables, which nothing on the device reads.

Run it on a font that has already been subsetted, or else there may be more
pairs than fit in the table.
"""
import sys

from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0


def kern_lookups(gpos):
    """The lookups that kern text in the Latin script's default language."""
    scripts = {record.ScriptTag: record.Script for record in gpos.ScriptList.ScriptRecord}
    script = scripts.get("latn") or scripts.get("DFLT")
    if script is None or script.DefaultLangSys is None:
        return []
    features = [gpos.FeatureList.FeatureRecord[i] for i in script.DefaultLangSys.FeatureIndex]
    indices = {i for f in features if f.FeatureTag == "kern" for i in f.Feature.LookupListIndex}
    return [gpos.LookupList.Lookup[i] for i in sorted(indices)]


def advance(value):
    return getattr(value, "XAdvance", 0) if value is not None else 0


def lookup_pairs(lookup, glyphs):
    """{(left, right): adjustment}, where the first subtable to match wins."""
    pairs = {}
    for subtable in lookup.SubTable:
        if subtable.LookupType == 9:  # an indirection, to allow for longer offsets
            subtable = subtable.ExtSubTable
        if subtable.LookupType != 2:
            continue
        if subtable.Format == 1:
            for left, pair_set in zip(subtable.Coverage.glyphs, subtable.PairSet):
                for record in pair_set.PairValueRecord:
                    pairs.setdefault((left, record.SecondGlyph), advance(record.Value1))
        else:
            # This matches any second glyph at all, so it also records zeros.
            lefts = subtable.ClassDef1.classDefs
            rights = subtable.ClassDef2.classDefs
            for left in subtable.Coverage.glyphs:
                row = subtable.Class1Record[lefts.get(left, 0)].Class2Record
                for right in glyphs:
                    pairs.setdefault((left, right), advance(row[rights.get(right, 0)].Value1))
    return pairs


def main(source, destination):
    font = TTFont(source)
    if "GPOS" in font:
        total = {}
        lookups = kern_lookups(font["GPOS"].table) if font["GPOS"].table.LookupList else []
        for lookup in lookups:
            for pair, value in lookup_pairs(lookup, font.getGlyphOrder()).items():
                total[pair] = total.get(pair, 0) + value
        total = {pair: value for pair, value in total.items() if value != 0}
        if total:
            subtable = KernTable_format_0()
            subtable.version = 0
            subtable.coverage = 1  # horizontal
            subtable.tupleIndex = None
            subtable.kernTable = total
            font["kern"] = newTable("kern")
            font["kern"].version = 0
            font["kern"].kernTables = [subtable]
    for tag in ("GPOS", "GSUB", "GDEF"):
        if tag in font:
            del font[tag]
    font.save(destination)


if __name__ == "__main__":
    main(*sys.argv[1:])
