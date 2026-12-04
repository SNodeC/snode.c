# SNode.C versioning policy

Keep build trees outside the source checkout; run CTest with a short TMPDIR (e.g. `/tmp/snc`), because the MariaDB fixtures reject long Unix-socket paths.

## Checkout, builds, and formatting

- Canonical source: `/home/voc/projects/snodec/snode.c/`.
- Manual builds: `/home/voc/projects/snodec/build/qtcreator/snode.c/<configuration>/`.
- Persistent agent builds: `/home/voc/projects/snodec/build/codex/snode.c/<configuration>/`.
- The stream write-queue measurements use `stream-write-queue-clang-release` in the persistent agent build root, with Clang 21, Release, and tests enabled. Task-controlled temporary compiler files use `/tmp/codex/build/snode.c/stream-write-queue/tmp/`.
- The complete copy-ownership work reuses that Release build with the control TUI and its tests enabled. Its temporary compiler files use `/tmp/codex/build/snode.c/full-ownership/tmp/`; measurements and preserved baseline DSOs are recorded under `local/docs/performance/copy-ownership-implementation-2026-12-04/`.
- Keep the committed formatting and analysis baseline self-contained. The CMake formatting modules retain repository-specific discovery adjustments: include `ci/*.cmake` and exclude the vendored `json-schema-validator` sources. Formatting remains an explicit target, separate from ordinary compilation.

## Release compatibility

Use semantic release versions `MAJOR.MINOR.PATCH`:

- Increment **major** for a backward-incompatible public API or ABI change.
- Increment **minor** for API additions or new features that preserve both API
  and ABI compatibility.
- Increment **patch** for backward-compatible bug fixes that preserve API and ABI
  compatibility. Correcting observable buggy behaviour can be a patch change.

Assess source and binary compatibility separately. In C++, adding a data member
to a public class or changing its virtual interface can break ABI even when
existing application source still compiles. Such changes require a major release.
Use the highest required increment among the changes included in a release.

A private data member added in existing padding of a class in an installed header
is ABI-compatible and requires a minor release only when all of the following
are demonstrated and recorded:

- `gdb ptype /o` or equivalent DWARF evidence shows identical `sizeof` and
  identical offsets for every pre-existing member.
- No installed inline code constructs the class, takes its `sizeof`, or accesses
  its members.
- The member is set by its default initializer and by every reset/init path.
- A probe built against the old header runs correctly with the new library.

Otherwise, the major-release rule applies.

Library VERSION follows the complete release version; SOVERSION follows its major
number. Version numbering does not automatically prove ABI compatibility.

The unreleased copy-ownership change makes `SocketWriter::writePuffer` storage contain an optional consumed prefix. This is an intentional protected-interface behavior break: the next release containing it requires a major version increment, even though no class data member or virtual function was added. Do not publish that development state as a compatible 3.x patch or minor release. Update VERSION/SOVERSION when a release is separately authorized.

The MCP libraries (`mcp-server`, `mcp-server-stdio`, and `mcp-server-http`), their installed headers under `mcp/server`, and the `snodec-dev` applications are EXPERIMENTAL: their API and ABI may change in a minor SNode.C release. The MCP libraries carry their own SOVERSION, incremented on every MCP ABI break independently of the SNode.C SOVERSION; their VERSION continues to follow the SNode.C release version. Changes to the MCP module never by themselves require a major SNode.C release. All other libraries remain subject to the compatibility rules above, including the padding rule.

Never create, move, or push a version tag without the user's explicit approval for that
tag and action. Approval to modify code, commit, push a branch, or run CI does not
authorize creating or pushing version tags. Do not infer release approval from
the versioning policy.

For an explicitly approved release, commit the matching VERSION file and create the
`vMAJOR.MINOR.PATCH` tag on that commit. Moving and force-pushing a release
tag also requires explicit approval for that tag and action. Ordinary development builds do not require a new version or tag.

## README documentation policy

- Never mention or link to the SNode.C book or its repository in any README or supporting README guide. This prohibition includes root links, deep links to examples (including WebSocket and Server-Sent Events), assets, raw-content URLs, reference-style or HTML links, alternate labels and redirects. Do not disguise or replace a direct book link with an indirect one.
- Include the required examples directly in the README collection, with the code, configuration, prerequisites, run instructions and expected results needed to follow them. Do not delegate required example content to the book repository.
- Check both link text and destinations before handing off README changes, including generated previews. Preserve one physical source line per prose paragraph.
- Follow the recorded owner requirements in `local/docs/readme-owner-findings.md` (local, untracked); do not mark pending changes complete merely because they have been recorded.
