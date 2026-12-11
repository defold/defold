#!/usr/bin/env python3
import argparse
from pathlib import Path


ROOT = Path(__file__).resolve().parent
TEMPLATE = ROOT.parents[1] / "com.dynamo.cr/com.dynamo.cr.bob/lib/report_template.html"
BEGIN = "<!-- BEGIN REPORT LIBRARIES -->"
END = "<!-- END REPORT LIBRARIES -->"
STYLES = ("css/bootstrap-3.3.6.min.css", "css/datatables-3.1.6.min.css")
SCRIPTS = ("js/d3-3.5.14.min.js", "js/datatables-3.1.6.min.js", "js/dimple.v2.1.6.min.js")


def inline(tag, mime, paths):
    parts = [f'<{tag} type="{mime}">']
    for path in paths:
        parts.append(f"/* source: {path} */")
        parts.append((ROOT / path).read_text(encoding="utf-8").rstrip())
    parts.append(f"</{tag}>")
    return "\n".join(parts)


def main():
    parser = argparse.ArgumentParser(description="Inline the libraries used by the standalone build report.")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--update", action="store_true", help="Update the checked-in report template.")
    modes.add_argument("--check", action="store_true", help="Check that the template matches the library files.")
    args = parser.parse_args()
    libraries = "\n".join((inline("style", "text/css", STYLES), inline("script", "text/javascript", SCRIPTS)))

    if not (args.update or args.check):
        print(libraries)
        return

    original = TEMPLATE.read_text(encoding="utf-8")
    before, begin, remainder = original.partition(BEGIN)
    _, end, after = remainder.partition(END)
    if not begin or not end:
        parser.exit(1, "The report template is missing its library markers.\n")

    updated = before + begin + "\n" + libraries + "\n" + end + after
    if updated != original:
        if args.check:
            parser.exit(1, "The report libraries are out of date. Run inline_libraries.py --update.\n")
        TEMPLATE.write_text(updated, encoding="utf-8")


if __name__ == "__main__":
    main()
