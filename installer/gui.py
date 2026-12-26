"""Compatibility entry point for older releases' self-updater and rebuild.txt.

Forwarding --root, --rebuild, --no-start, --self-update and --selftest to installer.core.window.
"""
import sys

from .core import window


def main(argv=None):
    return window.main(argv)


if __name__ == '__main__':
    sys.exit(main())
