# Default board of this application; override with make BOARD=...
BOARD = mega2560
# tools/test_all.sh also runs it with round robin slots (port/CONTRACT.md, Base)
TEST_VARIANTS = rr:-DRTOS_CFG_RR_SLOTS=1
