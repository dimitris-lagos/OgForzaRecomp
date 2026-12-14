/* gp_emit: turn the P image of a GP recording into C (gp_replay --emit-c).
 *
 * The output is one function, of type Dsp56kCompiled, with a label per
 * instruction that ran during the replay. Each label checks its words
 * against P memory, then runs the interpreter's own fast_exec / exec_op
 * with the opcode as a constant, so the compiler keeps only that opcode's
 * code. A word that differs, an address with no label, a stop, a WAIT, an
 * interrupt request or the end of the instruction budget hands back to the
 * interpreter with PC at the next instruction to run: the results are the
 * interpreter's, instruction by instruction.
 *
 * The file includes dsp56k.c with DSP56K_INTERNALS_ONLY defined; build it
 * with src/apu on the include path. It holds the title's DSP code as
 * constants: keep it with the title's other non-redistributable files. */
#define DSP56K_INTERNALS_ONLY
#include "dsp56k.c"

#include "gp_emit.h"

#define LA_NONE "0xFFFFFFFFu"

static void emit_check(FILE *f, uint32_t a, const uint32_t *p, int len)
{
    int i;
    fprintf(f, "    if (");
    for (i = 0; i < len; i++)
        fprintf(f, "%s(P[0x%04X] & 0xFFFFFF) != 0x%06X", i ? " || " : "", a + (uint32_t)i,
                p[a + (uint32_t)i] & M24);
    fprintf(f, ") { pc = 0x%04X; goto out; }\n", a);
}

/* Instructions per generated function. */
#define CHUNK 8

/* The end of a non-flow instruction whose last word is at `last`: the
 * hardware loop check, then the budget (and, after a bus access or a stack
 * operation, a stop or an interrupt). */
static void emit_tail(FILE *f, uint32_t last, uint32_t next, int bus)
{
    fprintf(f, "    if (0x%04X == la) { pc = loop_end(d, 0x%04X);"
               " la = (d->sr & SR_LF) ? d->la : " LA_NONE "; goto next; }\n", last, next);
    if (bus)
        fprintf(f, "    if (n >= max || d->stop_req || d->irq_pending != irq0)"
                   " { pc = 0x%04X; goto out; }\n", next);
    else
        fprintf(f, "    if (n >= max) { pc = 0x%04X; goto out; }\n", next);
}

/* Instructions that exec_op runs through its general switch, written out
 * with the same helpers and their operands as constants. Returns 0 for
 * anything else (exec_known then runs it). Outside an interrupt vector,
 * which is all compiled code runs: a call pushes the next address and SR,
 * as call() does there. */
static int emit_special(FILE *f, uint32_t a, const uint32_t *p, int op, uint32_t w,
                        int len, uint32_t next)
{
    uint32_t lo = w & 0xFF, mid = (w >> 8) & 0xFF, hi = (w >> 16) & 0xFF;
    uint32_t last = (a + (uint32_t)len - 1) & M24;

    if (op == OP_BLONG || op == OP_BSHORT) {
        uint32_t target;
        int kind;                       /* 0 jump, 1 call, 2 Bcc, 3 BScc */
        int cc = 0;
        if (op == OP_BLONG) {
            target = (a + (p[a + 1] & M24)) & M24;
            if (lo == 0xC0) kind = 0;
            else if (lo == 0x80) kind = 1;
            else { kind = (lo & 0x40) ? 2 : 3; cc = (int)(lo & 0xF); }
        } else {
            int32_t disp = (int32_t)((((w >> 6) & 0xF) << 5) | (w & 0x1F));
            int t = (int)((mid >> 2) & 3);
            if (disp & 0x100)
                disp -= 0x200;
            target = (a + (uint32_t)disp) & M24;
            kind = t == 3 ? 0 : t == 2 ? 1 : t == 1 ? 2 : 3;
            cc = (int)((mid >> 4) & 0xF);
        }
        fprintf(f, "    n++;\n");
        if (kind >= 2)
            fprintf(f, "    if (cond(d, %d)) {\n", cc);
        if (kind == 1 || kind == 3)
            fprintf(f, "        push(d, 0x%04X, d->sr);\n"
                       "        if (d->irq_pending != irq0) { pc = 0x%04X; goto out; }\n",
                    next, target);
        fprintf(f, "        pc = 0x%04X; goto next;\n", target);
        if (kind >= 2) {
            fprintf(f, "    }\n");
            emit_tail(f, last, next, 0);
        }
        return 1;
    }
    if (op == OP_RTS) {
        fprintf(f, "    n++;\n"
                   "    pc = tos_h(d) & 0xFFFFFF;\n"
                   "    pull(d);\n"
                   "    if (d->irq_pending != irq0) goto out;\n"
                   "    goto next;\n");
        return 1;
    }
    if (op == OP_MOVERL && (lo & 0x3F) >= 4 && (lo & 0x3F) < 0x28) {
        /* Data, address, offset and modifier registers only: none of them
         * is SR, LA, LC or the stack. */
        uint32_t ext = p[a + 1] & M24;
        int space = (int)(hi & 1), reg = (int)(lo & 0x3F);
        fprintf(f, "    {\n        uint32_t ea_ = (d->r[%u] + 0x%06Xu) & 0xFFFFFF;\n", mid & 7, ext);
        if (lo & 0x40)
            fprintf(f, "        reg_write(d, %d, mread(d, %d, ea_));\n", reg, space);
        else
            fprintf(f, "        mwrite(d, %d, ea_, reg_read(d, %d));\n", space, reg);
        fprintf(f, "    }\n    n++;\n");
        emit_tail(f, last, next, 1);
        return 1;
    }
    if (op == OP_ALUIS || op == OP_ALUIL) {
        /* CCR only. The long form reads its extension word through d->cur. */
        fprintf(f, "    d->cur = 0x%04X;\n    exec_alu_imm(d, %d, 0x%06X);\n    n++;\n", a, op, w);
        emit_tail(f, last, next, 0);
        return 1;
    }
    return 0;
}

/* The code of the instruction at a. falls: the next label written is the
 * instruction after it, so the code can run on into it. */
static void emit_one(FILE *f, uint32_t a, const uint32_t *p, int falls)
{
    uint32_t w = p[a] & M24, next;
    int len, op = classify(w, &len), kind = fast_kind(op, w, len);

    next = (a + (uint32_t)len) & M24;
    fprintf(f, "L_%04X: /* %s */\n", a, op_names[op]);
    emit_check(f, a, p, len);
    if (kind != FAST_NONE) {
        /* Cannot change the flow of control, SR, LA or LC. */
        int bus = kind == FAST_MOVE_MEM || kind == FAST_MOVERS;
        fprintf(f, "    fast_exec(d, %d, 0x%06X);\n    n++;\n", kind, w);
        fprintf(f, "    if (0x%04X == la) { pc = loop_end(d, 0x%04X);"
                   " la = (d->sr & SR_LF) ? d->la : " LA_NONE "; goto next; }\n", a, next);
        if (bus)
            fprintf(f, "    if (n >= max || d->stop_req || d->irq_pending != irq0)"
                       " { pc = 0x%04X; goto out; }\n", next);
        else
            fprintf(f, "    if (n >= max) { pc = 0x%04X; goto out; }\n", next);
    } else if (!emit_special(f, a, p, op, w, len, next)) {
        /* As step() runs it. */
        fprintf(f, "    d->extra = 0;\n"
                   "    exec_known(d, 0x%04X, 0x%06X, %d, %d);\n"
                   "    n += 1 + d->extra;\n"
                   "    if ((d->sr & SR_LF) && !d->flow && ((d->npc - 1) & 0xFFFFFF) == d->la)\n"
                   "        d->npc = loop_end(d, d->npc);\n"
                   "    pc = d->npc;\n"
                   "    la = (d->sr & SR_LF) ? d->la : " LA_NONE ";\n"
                   "    if (d->waiting) goto out;\n"
                   "    if (pc != 0x%04X) goto next;\n"
                   "    if (n >= max || d->stop_req || d->irq_pending != irq0) goto out;\n",
                a, w, op, len, next);
    }
    if (!falls)
        fprintf(f, "    pc = 0x%04X; goto dispatch;\n", next);
    fprintf(f, "\n");
}

int gp_emit_c(Dsp56k *d, const char *path, const char *name)
{
    const uint32_t psize = d->size[DSP56K_SPACE_P];
    const uint32_t *p = d->mem[DSP56K_SPACE_P];
    uint8_t *run;
    uint32_t *chunk_of;
    uint32_t a, count = 0, top = 0, top_insn = 0, first = 0, chunks = 0;
    int in_chunk = 0;
    FILE *f;

    if (!d->prof_pc)
        return -1;
    run = (uint8_t *)calloc(psize ? psize : 1, 1);
    chunk_of = (uint32_t *)calloc(psize ? psize : 1, sizeof *chunk_of);
    if (!run || !chunk_of) {
        free(run);
        free(chunk_of);
        return -1;
    }
    /* Instructions that ran, and whose words all lie inside P memory. */
    for (a = 0; a < psize; a++) {
        int len;
        if (!d->prof_pc[a])
            continue;
        (void)classify(p[a] & M24, &len);
        if (a + (uint32_t)len <= psize) {
            run[a] = (uint8_t)len;
            count++;
            top = a + (uint32_t)len;
            top_insn = a;
        }
    }
    f = fopen(path, "w");
    if (!f) {
        free(run);
        free(chunk_of);
        return -1;
    }
    fprintf(f, "/* Generated by gp_replay --emit-c from a GP recording: %u instructions.\n"
               " * Do not edit; generate again from a new recording instead.\n"
               " * See forza/tools/gp_replay/gp_emit.c. */\n", count);
    fprintf(f, "#define DSP56K_INTERNALS_ONLY\n#include \"dsp56k.c\"\n\n"
               "#if defined(_MSC_VER)\n#pragma warning(disable: 4505)\n"
               "#elif defined(__GNUC__)\n#pragma GCC diagnostic ignored \"-Wunused-function\"\n#endif\n\n");
    /* exec_op out of line: inlined at every site it bloats the function past
     * what the compiler optimises well. */
    fprintf(f, "#if defined(_MSC_VER)\n__declspec(noinline)\n#elif defined(__GNUC__)\n"
               "__attribute__((noinline))\n#endif\n"
               "static void exec_known(Dsp56k *d, uint32_t a, uint32_t w, int op, int len)\n"
               "{\n    exec_op(d, a, w, op, len);\n}\n\n");
    /* One function per CHUNK instructions: a single function with a label
     * per instruction grows past what compilers optimise (MSVC compiles it
     * without optimisation). Each chunk dispatches within itself and returns
     * to the driver for an address outside it. */
    fprintf(f, "typedef struct {\n"
               "    uint32_t pc, la;\n"
               "    int n, max, irq0, stop;\n"
               "} GpCtx;\n\n");
    for (a = 0; a < psize; a++) {
        if (!run[a])
            continue;
        if (in_chunk == 0) {
            fprintf(f, "static void chunk_%u(Dsp56k *d, GpCtx *c)\n{\n"
                       "    const uint32_t *P = d->mem[DSP56K_SPACE_P];\n"
                       "    uint32_t pc = c->pc, la = c->la;\n"
                       "    int n = c->n;\n"
                       "    const int max = c->max, irq0 = c->irq0;\n"
                       "    goto dispatch;\n\n", chunks);
            first = a;
        }
        chunk_of[a] = chunks + 1;
        {
            /* Whether the next label written is the next instruction. */
            uint32_t nr = a + 1, next = (a + (uint32_t)run[a]) & M24;
            while (nr < psize && !run[nr])
                nr++;
            emit_one(f, a, p, nr == next && in_chunk + 1 < CHUNK && a != top_insn);
        }
        if (++in_chunk == CHUNK || a == top_insn) {
            uint32_t b;
            fprintf(f, "next:\n"
                       "    if (n >= max || d->stop_req || d->irq_pending != irq0)\n"
                       "        goto out;\n"
                       "dispatch:\n"
                       "    switch (pc) {\n");
            for (b = first; b <= a; b++)
                if (run[b])
                    fprintf(f, "    case 0x%04X: goto L_%04X;\n", b, b);
            fprintf(f, "    default: goto leave;\n    }\n"
                       "out:\n"
                       "    c->stop = 1;\n"
                       "leave:\n"
                       "    c->pc = pc;\n"
                       "    c->la = la;\n"
                       "    c->n = n;\n}\n\n");
            in_chunk = 0;
            chunks++;
        }
    }
    fprintf(f, "static void (*const chunk_at[0x%04X])(Dsp56k *, GpCtx *) = {\n", top_insn + 1);
    for (a = 0; a <= top_insn; a++)
        if (chunk_of[a])
            fprintf(f, "    [0x%04X] = chunk_%u,\n", a, chunk_of[a] - 1);
    fprintf(f, "};\n\n");
    fprintf(f, "int %s(Dsp56k *d, int max);\n\n", name);
    fprintf(f, "int %s(Dsp56k *d, int max)\n{\n"
               "    GpCtx c;\n"
               "    if (d->size[DSP56K_SPACE_P] < 0x%04X)\n"
               "        return 0;\n"
               "    c.pc = d->pc;\n"
               "    c.la = (d->sr & SR_LF) ? d->la : " LA_NONE ";\n"
               "    c.n = 0;\n"
               "    c.max = max;\n"
               "    c.irq0 = d->irq_pending;\n"
               "    c.stop = 0;\n"
               "    while (!c.stop && c.pc <= 0x%04X && chunk_at[c.pc])\n"
               "        chunk_at[c.pc](d, &c);\n"
               "    d->pc = c.pc;\n"
               "    return c.n;\n}\n", name, top, top_insn);
    fclose(f);
    free(run);
    free(chunk_of);
    return (int)count;
}

int gp_counts_save(Dsp56k *d, const char *path)
{
    FILE *f;
    uint32_t n = d->size[DSP56K_SPACE_P];
    if (!d->prof_pc || !(f = fopen(path, "wb")))
        return -1;
    fwrite(&n, sizeof n, 1, f);
    fwrite(d->prof_pc, sizeof *d->prof_pc, n, f);
    fclose(f);
    return 0;
}

int gp_counts_add(Dsp56k *d, const char *path)
{
    FILE *f;
    uint32_t n = 0, a, c;
    if (!d->prof_pc || !(f = fopen(path, "rb")))
        return -1;
    if (fread(&n, sizeof n, 1, f) != 1 || n != d->size[DSP56K_SPACE_P]) {
        fclose(f);
        return -1;
    }
    for (a = 0; a < n && fread(&c, sizeof c, 1, f) == 1; a++)
        d->prof_pc[a] += c;
    fclose(f);
    return a == n ? 0 : -1;
}
