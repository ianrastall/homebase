"""Build the bundled Homebase name list from Scid's spellings0421.ssp."""

import argparse
import gzip
import io
import tarfile
from collections import defaultdict
from pathlib import Path

HEADER = "alias\tfamily\tgiven\tparticle\tsuffix\n"


def scid_players(source):
    active = False
    canonical = ""
    for raw in source:
        line = raw.strip()
        if line.startswith("@"):
            if active:
                return
            active = line.split()[0] == "@PLAYER"
        elif active and line and not line.startswith(("#", "%")):
            name = line.partition("#")[0].strip()
            if name.startswith("="):
                if canonical:
                    yield name[1:].strip(), canonical
            elif not raw[0].isspace():
                canonical = name
                if canonical:
                    yield canonical, canonical


def name_parts(name):
    family, separator, following = name.partition(", ")
    if not separator:
        return "", name, "", ""
    given, separator, suffix = following.rpartition(", ")
    return (family, given, "", suffix) if separator else (family, following, "", "")


def legal_fields(fields):
    return all(len(value.encode("utf-8")) <= 4096 and not any(c in value for c in "\x00\r\n\t") for value in fields)


def rows(source):
    spellings = defaultdict(set)
    canonical_names = set()
    for alias, canonical in scid_players(source):
        if alias == canonical:
            canonical_names.add(canonical)
        if alias and legal_fields((alias, canonical)):
            spellings[alias].add(canonical)

    for canonical in canonical_names:
        if not legal_fields((canonical,)):
            continue
        family, given, _, suffix = name_parts(canonical)
        if family and given:
            spellings[canonical.replace(", ", ",", 1)].add(canonical)
            if not suffix and any(sum(c.isalpha() for c in part) > 1 for part in given.split()):
                spellings[f"{given} {family}"].add(canonical)

    for alias, matches in sorted(spellings.items()):
        if alias in canonical_names or len(matches) != 1 or (len(alias.split()) == 1 and "," not in alias):
            continue
        canonical, = matches
        if not canonical or not legal_fields((alias, canonical)) or not any(c.isalpha() for c in alias):
            continue
        yield "\t".join(field.replace("\\", "\\\\") for field in (alias, *name_parts(canonical))) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scid_spellings", type=Path)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    with args.scid_spellings.open(encoding="utf-8") as source:
        entries = list(rows(source))
    data = (HEADER + "".join(entries)).encode("utf-8")
    member = tarfile.TarInfo("player-names.tsv")
    member.size = len(data)
    with args.archive.open("wb") as output, gzip.GzipFile(filename="", mode="wb", fileobj=output, mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w") as archive:
            archive.addfile(member, io.BytesIO(data))
    print(f"Wrote {len(entries):,} aliases")


if __name__ == "__main__":
    main()
