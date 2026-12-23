# Project Combine device databases in FuseCraft

`tools/xc95_tables.py` generates the XC9500XL and XC9500 device tables
`src/xc95fit/xc95_tables.c` from `xc9500xl.txt` and `xc9500.txt` in this
directory. The tables give the fuse layout, the routing choices of the
function block inputs and the pins of every package; the JEDEC decoder of
the simulator (`src/sim/jed95.c`) and the fitter `xc95fit` use them.
Nothing reads this directory at run time.

The pin maps of the XC9500XL catalog entries (`devices/fitters/xc9536xl.dev`,
`xc9572xl.dev`, `xc95144xl.dev`, `xc95288xl.dev`) follow the package
bonding in the same database.

`jed2svf` (`src/jed2svf/xc95.c`) programs these devices through JTAG; its
instruction set, in-system programming registers and programming times
follow the JTAG documentation of Project Combine for the two families.

## Origin

`xc9500xl.txt` and `xc9500.txt` are the text forms of the XC9500XL and
XC9500 databases of Project Combine:

- https://codeberg.org/prjunnamed/prjcombine, commit
  `57daaa0e381de7b306f54be8458adb44eab7394b`, file `databases/xc9500xl.txt`
  (SHA-256 `796e03f63825150ec965c5497abb72bd01dc671773964ab22c26f9ba2c90925d`).
- The same commit, file `databases/xc9500.txt`
  (SHA-256 `ef4de545e83bba332c76c5779f0a1b699d413b966df0994fae32084f4a768a69`).

The files are unchanged.

## Licence

Project Combine is available under the 0BSD license or the Apache License
2.0; FuseCraft uses it under 0BSD (`LICENSE-0BSD.txt`, the licence text of
the repository at that commit). The generated tables carry the same notice
in their header.

## Regenerating

    python3 tools/xc95_tables.py third_party/prjcombine/xc9500xl.txt \
        third_party/prjcombine/xc9500.txt -o src/xc95fit/xc95_tables.c

The generator rejects database items it does not know. The XC9500XV
database (`xc9500xv.txt`) has the same form and would be added as further
tables.

## CoolRunner-II

`coolrunner2.txt` is the unmodified database from the same
[Project Combine commit](https://codeberg.org/prjunnamed/prjcombine/src/commit/57daaa0e381de7b306f54be8458adb44eab7394b/databases/coolrunner2.txt).
SHA-256 is `0689cda6447bd8ffd9c2e8903a155e4c78b1ce85e7c1eb7fd7bc31d34955710c`.
The same 0BSD licence applies. CMake runs `tools/coolrunner2.py` to
generate the macrocell bonds, interconnect options, package positions
and global pin assignments in the build directory. The record order
follows the JEDEC layout in `public/coolrunner2` at that revision.
