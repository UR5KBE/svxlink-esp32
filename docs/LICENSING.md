# Licensing

> Status: **MIT selected** for this repository. Third-party dependencies retain
> their own licenses and copyright notices.

## Recommendation: GPL-3.0-or-later

The firmware is an alternative implementation of the SvxLink ESP32 firmware
and speaks the SvxReflector protocol. It is meant to be published as a
community project and may be combined with GPL-licensed reference material
and board descriptions. GPL-3.0-or-later is the safest choice:

* Compatible with the GPLv3 kv4p hardware/firmware ecosystem we take pin
  assignments from (facts only, but keeps the community clean).
* Compatible with SvxLink's GPLv2-or-later reference implementation, should a
  derived file ever be needed.
* Prevents closed-source forks of a project that is built on community work.

## Alternatives

| License | Verdict |
|---|---|
| GPL-3.0-or-later | Recommended. Strong copyleft, patent grant, compatible with the ecosystem. |
| GPL-2.0-or-later | Possible, but mixes awkwardly with GPLv3-only tooling and lacks an explicit patent grant. |
| Apache-2.0 | Permissive, patent grant, but allows closed forks; incompatible with GPLv2-only code. |
| MIT | Simplest, but no patent grant and no reciprocity. |

## Dependency compatibility

| Dependency | License | GPL-3.0 compatible |
|---|---|---|
| ESP-IDF | Apache-2.0 | yes |
| Opus (`components/esp-opus`) | BSD-3-Clause | yes |
| Adafruit 5x7 font | BSD | yes |
| SvxReflector protocol docs | public, GPLv2+ reference | facts, reimplemented |

The BSD and Apache-2.0 licenses are one-way compatible with GPLv3: their code
can be distributed as part of a GPLv3 work, provided copyright notices are
kept. See `docs/THIRD_PARTY.md`.

## Files to add when the license is chosen

1. `LICENSE` — full text of the chosen license.
2. SPDX headers in every source file:
   ```c
   /* SPDX-License-Identifier: GPL-3.0-or-later */
   /* Copyright (c) 2026 <author> */
   ```
3. A short "License" section in `README.md`.
4. `docs/THIRD_PARTY.md` is already in place and must stay in sync.

## Clean-room statement

No code was copied from the proprietary `svxlink_esp32.bin`. Protocol and
hardware behaviour were derived from public documentation and black-box
observation; see `docs/CLEANROOM.md`. The project can therefore be licensed
freely by its authors, subject to the third-party notices above.
