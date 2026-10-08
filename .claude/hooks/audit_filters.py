"""Audit the Visual Studio filter layout of every project (RULES.md sect. 32, rules F1f F1p F1s F1r F1u F1e F1d).

    python -I -S .claude/hooks/audit_filters.py [project root]      (default: the current directory)

Prints one ASCII line per finding and exits 0 (clean), 1 (findings) or 2 (a file could not be judged, or none was found:
never a pass). Meant for a verify script or a git pre-commit hook; it reads the files, whatever wrote them."""
import os
import sys

# python -I leaves the script's own directory off sys.path; the rule module imports hooklib from it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def main(argv):
    try:
        from rules.write import f1_vs_filters
        root = argv[1] if len(argv) > 1 else os.getcwd()
        violations, errors = f1_vs_filters.audit(root)
    except Exception as exc:
        print("filters audit: error %s" % type(exc).__name__)
        return 2
    if errors:
        return 2
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
