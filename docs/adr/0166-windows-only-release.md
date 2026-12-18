# ADR-0166: Windows-only editor releases

- **Status:** Accepted
- **Date:** 2026-12-18
- **Related:** [ADR-0102](0102-downloadable-release-builds.md), [ADR-0165](0165-editor-authoring-and-windows-distribution.md)

## Context

The full release matrix waits for every platform. Windows editor users also
need a distributable installer when only the Windows editor is being shipped.

## Decision

A `windows-v<version>` tag builds and publishes the Windows installer and its
checksum through a dedicated workflow. The version must match the root CMake
project version. The regular `v<version>` release continues to build the full
platform matrix.

## Consequences

Windows releases can ship independently. The installer remains unsigned and
uses the same install-tree packaging script as the full release.
