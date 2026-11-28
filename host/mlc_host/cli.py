"""Placeholder CLI; the link client and configure/manage/monitor commands arrive in Milestone 4."""
import argparse

from . import __name__ as pkg


def main() -> None:
    ap = argparse.ArgumentParser(prog="mlc", description="Mini Link Controller host tool")
    ap.add_argument("--version", action="version", version=f"{pkg} 0.1.0")
    ap.parse_args()
    ap.print_help()


if __name__ == "__main__":
    main()
