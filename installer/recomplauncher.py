"""Compatibility entry point for RecompLauncher's setup command."""
import sys

from .core.command import main

if __name__ == '__main__':
    sys.exit(main())
