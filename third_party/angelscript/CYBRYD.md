# AngelScript in CyBryd

Upstream: https://www.angelcode.com/angelscript/, SDK `angelscript_2.39.0.zip` (SHA-256
`f029bea4e52c360c750d3a805b80f9317d177241fadbc8f93845e38355d11287`). License: zlib (`LICENSE.txt`, the notice of
`include/angelscript.h`).

Kept: `angelscript/include`, `angelscript/source` (as `include/` and `source/`) and the add-ons `scriptstdstring`
and `scriptarray` (as `add_on/`). Upstream's project files, samples, docs and the other add-ons are not included. Local
changes, marked `CyBryd:` in the source, all in `add_on/scriptstdstring`:

- `ReleaseStdStringFactory()` frees the string factory before the process ends (upstream frees it only then, from a
  static object), so that an application that counts what is left allocated when it stops finds nothing there; the
  runtime calls it when its last script engine is released.
- The searches (`find`, `findLast`, `findFirstOf`, ..., `split`) take a time in proportion to the strings, whatever they
  hold: no line callback runs in them, and those of `std::string` could last for hours. `split("")` raises an exception
  instead of filling the memory. `regexFind` is not there any more: nothing can stop `std::regex`.

CyBryd builds the engine from `cmake/CyBrydAngelScript.cmake` with `AS_MAX_PORTABILITY`: every function is
registered with the generic calling convention (`asCALL_GENERIC`), so no assembly file is built and the same code
runs on every CPU.

To update: replace these folders from a newer SDK, update the version in this file and in
`THIRD_PARTY_NOTICES.md`, then run the AngelScript conformance suite (`cybryd_conformance_angelscript`).
