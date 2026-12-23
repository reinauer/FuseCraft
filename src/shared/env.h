/*
 * env.h - environment variables of FuseCraft and their LinCUPL names
 */
#ifndef FUSECRAFT_ENV_H
#define FUSECRAFT_ENV_H

/* The value of the environment variable `name` (FUSECRAFT_...).  When it is
 * not set, the variable's name from before the rename (LINCUPL_...) is read
 * instead, and the first use of it prints a warning on stderr.  The old
 * names go away in 4.0.  Returns NULL when neither is set. */
const char *fusecraft_getenv(const char *name);

#endif /* FUSECRAFT_ENV_H */
