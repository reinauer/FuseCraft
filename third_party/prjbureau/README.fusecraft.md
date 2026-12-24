# Project Bureau documentation in FuseCraft

`jed2svf` (`src/jed2svf/atf150x.c`) writes and plays the in-system
programming files of the ATF1502AS, ATF1504AS and ATF1508AS.  Its JTAG
instruction codes, programming sequences and waits, the layout of the flash
memory and the mapping between JEDEC fuses and flash bits follow the
documentation of Project Bureau.  The code is an independent implementation
in C; no file of Project Bureau is copied into FuseCraft, and nothing reads
this directory.

## Origin

- https://github.com/whitequark/prjbureau, commit
  `8b8a97122ec238b6a09868a4bc7def20acef798c`: `docs/jtag/as.rst` (JTAG
  instructions, memory layout, programming flows) and the coordinate
  functions in `util/device.py` that the page includes;
  `docs/options/program.rst` (the order of the configuration and JTAG
  words).
- Published at https://whitequark.github.io/prjbureau/.

## Licence

Project Bureau is under the 0BSD license (`LICENSE-0BSD.txt`, the licence
text of the repository at that commit).
