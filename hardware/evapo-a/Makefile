# Evapo controller rev A. `make` regenerates the KiCad project and every output
# from design/circuit.py and design/board.toml, and fails if ERC or DRC fail.
# See ../README.md.
NAME := evapo-a
VARIANTS := 4-zone
STABLE := 1
# The terminal blocks, the OLED socket and the programming header are
# through-hole: JLCPCB fits them as hand-soldered parts, or leave them out of the CPL.
ROUTE_LIMITS := --timeout 3600 --passes 30
FOOTPRINT_LIB := lib/Evapo.pretty
include ../flow.mk
