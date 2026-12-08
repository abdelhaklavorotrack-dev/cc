#!/usr/bin/env python3
"""Summarise CTest JUnit XML files as Markdown (for $GITHUB_STEP_SUMMARY).

Usage: tools/junit_summary.py <title> <junit.xml> [more.xml ...]
Exits 0 even when tests failed; ctest's own exit code gates the job.
"""
import sys
import xml.etree.ElementTree as ET


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    title, paths = sys.argv[1], sys.argv[2:]
    total = failed = skipped = 0
    seconds = 0.0
    failures = []
    for path in paths:
        try:
            root = ET.parse(path).getroot()
        except (OSError, ET.ParseError) as exc:
            print(f"> {title}: could not read `{path}` ({exc})")
            continue
        for case in root.iter("testcase"):
            total += 1
            seconds += float(case.get("time") or 0.0)
            if case.find("failure") is not None or case.find("error") is not None:
                failed += 1
                failures.append(case.get("name", "?"))
            elif case.find("skipped") is not None:
                skipped += 1
    passed = total - failed - skipped
    print(f"### {title}")
    print()
    print("| Total | Passed | Failed | Skipped | Time |")
    print("|------:|-------:|-------:|--------:|-----:|")
    print(f"| {total} | {passed} | {failed} | {skipped} | {seconds:.0f} s |")
    if failures:
        print()
        print("Failed: " + ", ".join(f"`{name}`" for name in failures[:50]))
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
