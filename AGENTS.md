# SNode.C versioning policy

Keep build trees outside the source checkout; run CTest with a short TMPDIR (e.g. `/tmp/snc`), because the MariaDB fixtures reject long Unix-socket paths.

## Checkout, builds, and formatting

- Canonical source: `/home/voc/projects/snodec/snode.c/`.
- The GCC Release build for the local stdio deployment uses `/home/voc/projects/snodec/build/codex/snode.c/local-stdio-release/`. Its `root/usr/local/` stage combines the framework and its consumers. Preserve `rollback/` while the installation is active.
- The v6.0.0 release gate uses `/home/voc/projects/snodec/build/codex/snode.c/v6-release-gate/` with a private `stage/`; its GCC Release build includes framework and control tests.
- Manual builds: `/home/voc/projects/snodec/build/qtcreator/snode.c/<configuration>/`.
- Persistent agent builds: `/home/voc/projects/snodec/build/codex/snode.c/<configuration>/`.
- MQTTMCP qualification reuses `mqttmcp-79fcd5d-gcc` and `mqttmcp-79fcd5d-asan` under the persistent agent build root. Each stages its matching SDK in `stage/`. The directory names identify the original baseline. Check the source revision before reusing a stage.
- The stream write-queue measurements use `stream-write-queue-clang-release` in the persistent agent build root, with Clang 21, Release, and tests enabled. Task-controlled temporary compiler files use `/tmp/codex/build/snode.c/stream-write-queue/tmp/`.
- The complete copy-ownership work reuses that Release build with the control TUI and its tests enabled. Its temporary compiler files use `/tmp/codex/build/snode.c/full-ownership/tmp/`; measurements and preserved baseline DSOs are recorded under `local/docs/performance/copy-ownership-implementation-2026-12-04/`.
- Keep the committed formatting and analysis baseline self-contained. The CMake formatting modules retain repository-specific discovery adjustments: include `ci/*.cmake` and exclude the vendored `json-schema-validator` sources. Formatting remains an explicit target, separate from ordinary compilation.

## Release compatibility

SNode.C v6.0.0 is an A-level release: custom MQTT transports and derived packet code require source changes. Consumers select SNode.C 6.0.0 or a later 6.x release through the existing CMake discovery calls and package range `>=6.0.0,<7.0.0`, then rebuild against matching headers and libraries. MQTTSuite retains its independent release version.

Starting with `v4.0.0`, use `vA.B.C` according to the action required of existing consumers to remain compatible:

- **Major (A)** — Existing consumers must change their source code to work with the new version.
- **Minor (B)** — Existing consumers must recompile or relink. Their source code stays valid.
- **Patch (C)** — Existing consumers can run their existing binaries as they are.

The highest required action wins (**A > B > C**). Incrementing A resets B and C to zero. Incrementing B resets C to zero. A compatible API addition belongs to C when existing consumers can continue using their binaries unchanged.

Library VERSION follows the complete release version. The current framework SOVERSION scheme follows A.B; MCP libraries retain their independent SOVERSION. Version numbering alone does not prove compatibility.

`v4.0.0` establishes the new numbering baseline on the merged copy-ownership implementation. Its protected `SocketWriter::writePuffer` storage can contain a consumed prefix; subclasses using that storage must follow the documented unsent-suffix invariant.

The MCP libraries (`mcp-server`, `mcp-server-stdio`, and `mcp-server-http`), installed headers under `mcp/server`, and `snodec-dev` applications remain EXPERIMENTAL. Their VERSION follows the framework release, and their independent SOVERSION is incremented on an MCP ABI break. Classify framework release increments by the required consumer action above; experimental status does not waive that rule.

Never create, move, or push a version tag without the user's explicit approval for that
tag and action. Approval to modify code, commit, push a branch, or run CI does not
authorize creating or pushing version tags. Do not infer release approval from
the versioning policy.

For an explicitly approved release, commit the matching VERSION file and create the
`vA.B.C` tag on that commit. Moving and force-pushing a release
tag also requires explicit approval for that tag and action. Ordinary development builds do not require a new version or tag.

## README documentation policy

- Never mention or link to the SNode.C book or its repository in any README or supporting README guide. This prohibition includes root links, deep links to examples (including WebSocket and Server-Sent Events), assets, raw-content URLs, reference-style or HTML links, alternate labels and redirects. Do not disguise or replace a direct book link with an indirect one.
- Include the required examples directly in the README collection, with the code, configuration, prerequisites, run instructions and expected results needed to follow them. Do not delegate required example content to the book repository.
- Check both link text and destinations before handing off README changes, including generated previews. Preserve one physical source line per prose paragraph.
- Follow the recorded owner requirements in `local/docs/readme-owner-findings.md` (local, untracked); do not mark pending changes complete merely because they have been recorded.

The authoritative CI build is controlled by core-ci on vchrist.
