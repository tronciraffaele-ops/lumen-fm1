#!/usr/bin/env python3
"""Copia dalle impostazioni (engine/params.c) le tabelle dei preset di LEAD e AURA in un .h per strumenti.c."""
import re, sys
s = open(sys.argv[1]).read()
out = []
for m in ("NGPRESET", "NLPRESET"):
    out.append(re.search(r"#define %s \d+u" % m, s).group(0))
out.append("#define LP_CUSTOM 33u")
for start in ("static const char *const GLINT_NAME", "static const uint8_t GLINT_PRESET",
              "static const char *const LEAD_PRESET_NAME", "static const uint8_t LEAD_PRESET["):
    i = s.index(start)
    j = s.index("};", i) + 2
    out.append(s[i:j])
out.append(re.search(r"static const float GLINT_RATIO\[13\] = \{[^}]*\};", s).group(0))
open(sys.argv[2], "w").write("\n".join(out) + "\n")
