# RE4k fuse maps in FuseCraft

`tools/lc4k_tables.py` generates the ispMACH 4000 device tables
`src/lc4k/lc4k_tables.c` from the fuse maps of RE4k: the product term
array, the GLB input multiplexers, the macrocell, I/O cell, GLB and device
configuration fields and the pins of every package of the LC4032, LC4064
and LC4128 dies. The LC4256, LC4384 and LC4512 dies come from other
inputs of the generator, which must agree with RE4k on the small dies.
The JEDEC decoder of the simulator (`src/sim/jed4k.c`),
`jedinspect` and `jededit` use the tables. Nothing reads RE4k at run time,
and no file of RE4k is copied into FuseCraft.

## Origin

- https://github.com/bcrist/re4k, commit
  `fd116f87057bc391a0e3c022c8e91d663a24c281`: the `*.sx` fuse maps and
  `pins.csv` of the device directories in `LC4032`, `LC4064` and `LC4128`.

## Licence

RE4k is under the MIT license (`LICENSE-MIT.txt`, the licence text of the
repository at that commit). The generated tables carry the same notice in
their header.

## Regenerating

    python3 tools/lc4k_tables.py RE4K PARTS ARRAYS BSDLDIR GRPDIR CFGDIR PINDIR \
        -o src/lc4k/lc4k_tables.c

with RE4K a checkout of that commit; the other inputs (the part list, the
array sizes and JTAG IDs of the parts, their boundary-scan descriptions,
the GLB input multiplexer and configuration fuse tables of every die and
the pin files of the packages) are described at the top of the script. The generator rejects items it
does not know and checks every package of a die against the others.
