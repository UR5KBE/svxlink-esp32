# Third-party components

OpenSvx includes or links against the following third-party code. All of it is
compatible with the license finally chosen for this project (see
`docs/LICENSING.md`).

| Component | Version | License | Location | Notes |
|---|---|---|---|---|
| ESP-IDF | 5.2.3 | Apache-2.0 | external SDK | Not vendored; built against it |
| Opus (via `esp-opus` component) | 1.5.x | BSD-3-Clause (Xiph.Org, Skype, Microsoft) | `components/esp-opus/` | Vendored source, unmodified |
| Adafruit GFX 5x7 font | glcdfont.c | BSD-2-Clause / BSD-3-Clause | `main/font5x7.c` | Font table only, 256 glyphs |

## Opus

Opus is Copyright (c) 2001-2023 Xiph.Org Foundation, Skype Limited and
Microsoft Corp. It is distributed under the 3-clause BSD license. The full
text is in `components/esp-opus/COPYING`. Patent licensing statements are
collected in `components/esp-opus/LICENSE_PLEASE_READ.txt`.

The vendored copy is the ESP-IDF port published as `esp-opus` (v1.0.5) and is
kept unmodified so it can be updated by replacing the directory.

## Adafruit GFX font

```
Copyright (c) 2012 Adafruit Industries. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

  * Redistributions of source code must retain the above copyright notice,
    this list of conditions and the following disclaimer.
  * Redistributions in binary form must reproduce the above copyright notice,
    this list of conditions and the following disclaimer in the documentation
    and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## Protocol reference

The SvxReflector v2 wire protocol was implemented from the public,
GPL-licensed SvxLink sources and from black-box observation. No code was
copied; see `docs/CLEANROOM.md`. The protocol itself is not copyrightable, but
we acknowledge SvxLink/SvxReflector by Tobias Blomberg / SM0SVX as the
reference implementation.

## Hardware references

* kv4p HT GPIO, audio-bias, and SA818 startup behavior — verified against the
  publicly available kv4p-ht firmware sources (GPL-3.0). OpenSVX implements
  its own SvxReflector audio path and does not copy firmware source code.
* SA818/SA868 AT command set — from the public module datasheet and the
  `sa818.py` utility.
