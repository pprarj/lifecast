# LikenessAPI.h

The plugin interface of the Likeness mod, version 3 (version 1, plus GetHotkey appended in version 2, plus Parse,
GenerateFromSpec, Next and the "sections" result field appended in version 3), copied as it is (not edited).
Source: Likeness 1.3.0, file api/LikenessAPI.h.
Licence: MIT, in the LICENSE next to it.

sha256 (first 16 hex) of LikenessAPI.h: 6a687462ab768378

The Lifecast uses it only when the Likeness answers at runtime; the Likeness is never a dependency. It asks for
version 3 first and for version 2 when a Likeness that does not know version 3 refuses it.
