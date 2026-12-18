Host-side tools for the opt-in embedded zh-TW font ("OrbitInk Kai"). They live here, outside
`lib/`, because PlatformIO compiles every source file under a library directory into the
firmware: `pack_embedded_font.cpp` has its own `main()`.

- `build_embedded_font.py`: builds the private asset (see its docstring).
- `pack_embedded_font.cpp` + `EmbeddedFontPacker.h`: the packer, sharing the firmware codec.
