// The patches for ps3dev's tools and PSL1GHT, shown in the Patches tab of board.html, which can also save to this file.
// One JSON object per line; the states are in board.html.
const PATCHES = [
  {"n": 1, "repo": "PSL1GHT", "title": "rsxSetVertexProgramConstants writes wrong constants", "file": "psl1ght/rsxSetVertexProgramConstants.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 2, "repo": "ps3toolchain", "title": "newlib setjmp/longjmp lose the upper half of registers", "file": "ps3toolchain/newlib-1.20.0-setjmp-64bit.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 3, "repo": "PSL1GHT", "title": "rsxSetupContextData puts the buffer end too far away", "file": "psl1ght/rsxSetupContextData-end.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 4, "repo": "PSL1GHT", "title": "rsxSetUserCallback stores a callback that cannot be called", "file": "psl1ght/rsxSetUserCallback.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 5, "repo": "PSL1GHT", "title": "usbRegisterExtraLdd passes a structure on its own stack", "file": "", "state": "check", "ps3": "todo", "pr": ""},
  {"n": 6, "repo": "ps3toolchain", "title": "GCC: 4-byte pointers for C (-mptr32)", "file": "ps3toolchain/gcc-13.2.0-mptr32.patch", "state": "sent", "ps3": "pass", "pr": "https://github.com/ps3dev/ps3toolchain/pull/158"},
  {"n": 7, "repo": "PSL1GHT", "title": "No call to set the line width", "file": "psl1ght/rsxSetLineWidth.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 8, "repo": "PSL1GHT", "title": "Only two vertex data types have names", "file": "psl1ght/vertex-data-types.patch", "state": "test", "ps3": "todo", "pr": ""},
  {"n": 9, "repo": "PSL1GHT", "title": "sendto fails if sin_len is 0", "file": "", "state": "check", "ps3": "todo", "pr": ""},
  {"n": 10, "repo": "PSL1GHT", "title": "Draws after a flip are lost until state is bound again", "file": "", "state": "check", "ps3": "todo", "pr": ""},
  {"n": 11, "repo": "PSL1GHT", "title": "Migration note for the shader structures", "file": "psl1ght/shader-structure-migration.patch", "state": "ready", "ps3": "na", "pr": ""},
  {"n": 12, "repo": "ps3toolchain", "title": "GCC: -Os crashes on ordinary functions", "file": "ps3toolchain/gcc-13.2.0-os-register-helpers.patch", "state": "sent", "ps3": "pass", "pr": "https://github.com/ps3dev/ps3toolchain/pull/156"},
  {"n": 13, "repo": "ps3toolchain", "title": "GCC: -ffp-contract=on silently means off", "file": "ps3toolchain/gcc-13.2.0-fp-contract-on.patch", "state": "sent", "ps3": "na", "pr": "https://github.com/ps3dev/ps3toolchain/pull/157"},
  {"n": 14, "repo": "ps3toolchain", "title": "GCC: 4-byte long (-mlong32); submit after entry 6", "file": "ps3toolchain/gcc-13.2.0-mlong32.patch", "state": "sent", "ps3": "pass", "pr": "https://github.com/ps3dev/ps3toolchain/pull/159"},
  {"n": 15, "repo": "PSL1GHT", "title": "msgdialog sample has no OK button", "file": "psl1ght/msgdialog-ok-button.patch", "state": "merged", "ps3": "pass", "pr": "https://github.com/ps3dev/PSL1GHT/pull/204"},
  {"n": 16, "repo": "ps3dev", "title": "Release: pkg-config and libtool files name the build machine's folder", "file": "ps3dev/release-paths.patch", "state": "ready", "ps3": "na", "pr": ""},
  {"n": 17, "repo": "PSL1GHT", "title": "sprxlinker accepts programs whose imports are lost", "file": "psl1ght/sprxlinker-stray-imports.patch", "state": "ready", "ps3": "na", "pr": ""},
  {"n": 18, "repo": "PSL1GHT", "title": "No call for the vertex data base offset", "file": "", "state": "check", "ps3": "todo", "pr": ""},
  {"n": 19, "repo": "PSL1GHT", "title": "Inline versions of the small state calls", "file": "", "state": "check", "ps3": "na", "pr": ""}
];
