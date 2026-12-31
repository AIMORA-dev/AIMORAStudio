# AIMORA Studio · Client protocol

[![Studio CI](https://github.com/AIMORA-dev/AIMORAStudio/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/AIMORA-dev/AIMORAStudio/actions/workflows/ci.yml)
[Platform architecture](https://github.com/AIMORA-dev/AIMORAPlatform) · [Engineering manual](https://aimora-dev.github.io/AIMORAResources/)

This public repository defines how an AIMORA client identifies a message before the service interprets its contents. It currently provides the TypeScript envelope and a test. The public package has no graphical editor or downloadable desktop application.

## Read the message format

The [protocol definition](protocol/src/index.ts) specifies three fields.

| Field | Role |
| --- | --- |
| `protocolRevision` | Identifies the format. The current constant is `0.1.0`. |
| `messageType` | Names the requested operation or response. |
| `payload` | Carries the data for that message. The generic type alone does not validate its contents. |

The [project model](https://github.com/AIMORA-dev/AIMORAPlatform/tree/main/AIMORAProject) defines engineering data. Clients should preserve project identifiers, units and revision information when presenting results.

## Check a change

With Node.js 20 or later, run `npm test` from the repository root. The [test](test/) checks the exported revision and envelope. It does not exercise a live service or a solver.

[Contributing](CONTRIBUTING.md) · [Release notes](CHANGELOG.md) · [Citation](CITATION.cff)

## Licence

This repository's AIMORA-authored content is distributed under the PolyForm Noncommercial License 1.0.0. Research, education, personal study, public-interest noncommercial use, and other purposes permitted by that licence are free; commercial use requires a separate written agreement with Ahmed Elkholy <ahmed_elkholy@f-eng.tanta.edu.eg>. There is no licence key, activation, telemetry, or technical feature restriction. Clearly identified third-party material retains its own terms, and copies received under an earlier licence retain those prior grants.
