# Project Combine XC9500XL and XC9500 databases in lincupl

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
2.0; lincupl uses it under 0BSD (`LICENSE-0BSD.txt`, the licence text of
the repository at that commit). The generated tables carry the same notice
in their header.

## Regenerating

    python3 tools/xc95_tables.py third_party/prjcombine/xc9500xl.txt \
        third_party/prjcombine/xc9500.txt -o src/xc95fit/xc95_tables.c

The generator rejects database items it does not know. The XC9500XV
database (`xc9500xv.txt`) has the same form and would be added as further
tables.
