# JEDEC compatibility

The owner of reinauer/jed2pld authorized inclusion of its source and
tests under BSD-2-Clause on 13 December 2026. The baseline is commit
756f15a3abc60f686ac4eb2d2ba586b92277da29, by Stefan Reinauer.
Copyright (c) 2026, the JED2PLD team. See the FuseCraft LICENSE for the
BSD-2-Clause terms.

The standalone tests take the absolute path of the program in JED2PLD.
They build their own inputs and exercise 80 layouts. Keep the fixed
probes independent of the FuseCraft device generator.
