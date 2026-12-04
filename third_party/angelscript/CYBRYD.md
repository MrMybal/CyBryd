# AngelScript in CyBryd

Upstream: https://www.angelcode.com/angelscript/, SDK `angelscript_2.39.0.zip` (SHA-256
`f029bea4e52c360c750d3a805b80f9317d177241fadbc8f93845e38355d11287`). License: zlib (`LICENSE.txt`, the notice of
`include/angelscript.h`).

Kept: `angelscript/include`, `angelscript/source` (as `include/` and `source/`) and the add-ons `scriptstdstring`
and `scriptarray` (as `add_on/`). Local changes: none to the sources. Upstream's project files, samples, docs and
the other add-ons are not included.

CyBryd builds the engine from `cmake/CyBrydAngelScript.cmake` with `AS_MAX_PORTABILITY`: every function is
registered with the generic calling convention (`asCALL_GENERIC`), so no assembly file is built and the same code
runs on every CPU.

To update: replace these folders from a newer SDK, update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run the AngelScript conformance suite (`cybryd_conformance_angelscript`).
