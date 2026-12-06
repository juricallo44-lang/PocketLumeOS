# helix_aac

The RealNetworks Helix fixed-point HE-AAC decoder, used by `AudioService`
for `.aac` (ADTS) and `.m4a` (AAC in MP4) music.

- Source: `src/libhelix-aac` of https://github.com/pschatzmann/arduino-libhelix
  at tag v0.9.4 (commit 6183305), copied unmodified. Only the decoder's C
  files were taken; that project's own C++ wrapper (GPL-3.0) and its copy of
  the MP3 decoder are not used (the MP3 decoder comes from the framework).
- License: the decoder files are under the RealNetworks Public Source
  License (`RPSL.txt`) or, for RCSL licensees, the RealNetworks Community
  Source License (`RCSL.txt`), as their headers say. Copyright (c) 1995-2005
  RealNetworks, Inc.
- Ours (MIT, like the rest of PocketlumeOS): `src/ConfigHelix.h`,
  `src/utils/helix_memory.h`, `src/utils/helix_memory.c` and
  `src/utils/helix_pgm.h`, which stand in for that project's helpers.
- Built with `-w`: the warnings are in the third-party decoder sources.
