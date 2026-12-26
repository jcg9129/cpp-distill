<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Recorded Ubuntu snapshots

Both releases use **20261117T000000Z**. On 2026-11-17 we downloaded only the
following metadata (no compiler binaries), decompressed it, and checked the
Package, Version, Filename and SHA256 fields for all nine packages enumerated
by `ubuntu.packages()` / `install-ubuntu.sh`:

| Release | Snapshot index | SHA256 of Packages.xz | All nine revisions |
| --- | --- | --- | --- |
| 24.04 | [noble-updates/main/amd64](https://snapshot.ubuntu.com/ubuntu/20261117T000000Z/dists/noble-updates/main/binary-amd64/Packages.xz) | `04b862616ab280fb804b7e4b76644267c20c8c2539f4f4a667294f56a4259762` | `13.3.0-6ubuntu2~24.04.1` |
| 26.04 | [resolute/main/amd64](https://snapshot.ubuntu.com/ubuntu/20261117T000000Z/dists/resolute/main/binary-amd64/Packages.xz) | `ed9ac41cb263efaecc5a06a0742dc56570e2fb5ff94c4f2e4b2fbdcddd73cf24` | `15.2.0-16ubuntu1` |

The corresponding Release files date from 2026-11-16 17:31:46 UTC and
2026-04-23 17:07:15 UTC. The nine records include both the small frontend
packages and their x86-64 binaries, base and development packages; finding
only `g++` would not suffice. Paths are under `pool/main/g/gcc-13/` and
`pool/main/g/gcc-15/` respectively. This is direct evidence that the pinned
revisions exist at the chosen timestamps, rather than an inference from the
current archive. [Ubuntu documents timestamped acquisition](https://snapshot.ubuntu.com/).

APT uses only the recorded snapshot, retains signature verification, and
checks every installed revision. Availability hashes the compressed indexes
against Release metadata, then downloads every exact `.deb` and checks its
SHA256/SHA512 and size from that index. This metadata check uses HTTPS; the installer
additionally authenticates the Release with Ubuntu's archive keyring. Runtime
packages remain the runner's versions as before; this is still an approximate
snapshot. CI reproduction must confirm unchanged output bytes.

## SPOJ: Ubuntu 26.10 (Stonking Stingray), 2026-12-26

The [official series API](https://api.launchpad.net/1.0/ubuntu/stonking)
identifies Stonking as 26.10; [Questing](https://api.launchpad.net/1.0/ubuntu/questing)
is 25.10. The [published-source API](https://api.launchpad.net/1.0/ubuntu/+archive/primary?ws.op=getPublishedSources&source_name=gcc-16&exact_match=true&status=Published)
and [g++-16 package page](https://packages.ubuntu.com/stonking/g++-16) show
`16.2.0-3ubuntu1`; [libc6](https://packages.ubuntu.com/stonking/libc6) is
`2.44-1ubuntu2`. This fits the observed compiler/glibc releases, but does not
identify SPOJ's deployed build.

Metadata downloaded on 2026-12-26, without installing/executing any compiler:

| Snapshot index at `20261226T000000Z` | SHA256 of downloaded Packages.xz | Exact package evidence |
| --- | --- | --- |
| [stonking/main/amd64](https://snapshot.ubuntu.com/ubuntu/20261226T000000Z/dists/stonking/main/binary-amd64/Packages.xz) | `908c3af5fd276f5972e6e865121469c51452d448ac2c34d1393222c6d95195be` | `gcc-16-base=16.2.0-3ubuntu1`; `libc6` and `libc6-dev=2.44-1ubuntu2` |
| [stonking/universe/amd64](https://snapshot.ubuntu.com/ubuntu/20261226T000000Z/dists/stonking/universe/binary-amd64/Packages.xz) | `c65d8b0e9abc7701a78cf1125c0f19e64a258efe9855148d16079514e579725d` | The other eight members of `ubuntu.packages('16')`, all `16.2.0-3ubuntu1` |

The [Release metadata](https://snapshot.ubuntu.com/ubuntu/20261226T000000Z/dists/stonking/Release)
dates from 2026-10-15 12:18:34 UTC. Stonking publishes **SHA512** fields in both
Release and package records, without SHA256. The SHA256 values above record
the downloaded indexes for review; availability uses the published SHA512
digests and sizes to verify indexes and every full `.deb`. The installer
already enables main/universe and authenticates APT metadata with the archive
key. `ubuntu.components()` adds universe only for Stonking, retaining the
previous main-only availability plans for Noble/Resolute.

The [official Ubuntu container tag API](https://hub.docker.com/v2/repositories/library/ubuntu/tags/26.10)
returned multi-platform index digest
`sha256:29ac5e68db830ab61b7d77c1ffdb78c73f0631de88a5d77bf4399868f64f38dd`
on 2026-12-26 (tag last updated 2026-11-23). `matrix.py` pins it for acquisition;
availability also verifies its complete linux/amd64 content. This remains an
approximate profile with no asserted judge `build`.
