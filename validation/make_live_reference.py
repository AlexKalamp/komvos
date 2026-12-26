#!/usr/bin/env python3
"""Runs ngspice on every circuit in validation/live, whose parts change during the run.

ngspice has no .change: see ngspice_deck.py for how each one is written for it. Everything else is as in
make_transient_reference.py. Usage: python3 validation/make_live_reference.py [NAME...]
"""

from make_transient_reference import main

if __name__ == "__main__":
    main("live")
