/* gp_emit: see gp_emit.c. */
#ifndef GP_EMIT_H
#define GP_EMIT_H

#include "dsp56k.h"

/* Write the instructions that ran on d since dsp56k_profile(d, 1) (its
 * execution counts) as a Dsp56kCompiled function called `name`, compiled
 * from d's current P memory. Returns the number of instructions written,
 * or -1 (no counts, or the file cannot be written). */
int gp_emit_c(Dsp56k *d, const char *path, const char *name);

/* The execution counts behind --emit-c, kept in a file so that several
 * recordings can add up to one emitted program: save writes d's counts,
 * add adds a saved file's to them. 0, or -1 (no counts, another P size, or
 * a file error). */
int gp_counts_save(Dsp56k *d, const char *path);
int gp_counts_add(Dsp56k *d, const char *path);

#endif
