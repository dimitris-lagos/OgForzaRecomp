#ifndef FORZA_NATIVE_SELECT_H
#define FORZA_NATIVE_SELECT_H

/* Which of the functions in src/native a build uses. recomp_manual.c leads each
 * wrapper sub_X to nat_X; a name listed here goes to the lifted sub_X_gen instead.
 * Read by recomp_manual.c, by main.c (the run log) and by the tests.
 *
 * 32-bit x86: all of them. x64: all but those that no test has compared with the
 * lifted code there (tests/tree_replay, tests/render_replay). A function that an
 * enabled one calls as plain C is not switched off by a line here. */
#if defined(FZ_NATIVE_FILES) && !defined(_M_IX86)
#define FZ_NATIVE_KEPT_LIFTED 4
#define nat_000B2E00 sub_000B2E00_gen      /* Race_AdvanceTime: once a frame, above the captured call */
#define nat_000F48F0 sub_000F48F0_gen      /* CCollObjList_Draw: no capture draws */
#define nat_000FA000 sub_000FA000_gen      /* Frame_GetWorldMatrix */
#define nat_00101F60 sub_00101F60_gen      /* CWCStreamWorldGame_Update */
#else
#define FZ_NATIVE_KEPT_LIFTED 0
#endif

#endif
