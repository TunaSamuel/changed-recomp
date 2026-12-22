# Third-party decoders

Whiteout ships no game files. These single-file libraries decode the player's
own music and sound:

| File | Project | Version | Licence | Source |
| --- | --- | --- | --- | --- |
| `stb_vorbis.c` | stb_vorbis | 1.25 | Public domain (dual MIT) | https://github.com/nothings/stb |
| `stb_truetype.h` | stb_truetype | 1.26 | Public domain (dual MIT) | https://github.com/nothings/stb |

`stb_vorbis.c` is compiled as C by the Makefile. `stb_truetype.h` is built
into `src/render/render.cpp`. See the licence text at the end of each file.
