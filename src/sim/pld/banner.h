/* SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026, the JED2PLD team
 */
#ifndef JED2PLD_BANNER_H
#define JED2PLD_BANNER_H

/* JED2PLD_VERSION is normally supplied by the build (see Makefile). */
#ifndef JED2PLD_VERSION
#define JED2PLD_VERSION "dev"
#endif

#ifndef JED2PLD_GIT_HASH
#define JED2PLD_GIT_HASH "unknown"
#endif

#define JED2PLD_BANNER(prefix)                                                                           \
    prefix "JED2PLD -- JEDEC fuse map to PLD source disassembler (Version " JED2PLD_VERSION "-"             \
        JED2PLD_GIT_HASH " [" __DATE__ "])\n" prefix                                                     \
           "Copyright (c) the JED2PLD team, 2026\n"

#endif
