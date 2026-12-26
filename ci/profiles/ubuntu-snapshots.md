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
key. `ubuntu.components()` adds universe for Stonking (and now Focal), retaining the
previous main-only availability plans for Noble/Resolute.

The [official Ubuntu container tag API](https://hub.docker.com/v2/repositories/library/ubuntu/tags/26.10)
returned multi-platform index digest
`sha256:29ac5e68db830ab61b7d77c1ffdb78c73f0631de88a5d77bf4399868f64f38dd`
on 2026-12-26 (tag last updated 2026-11-23). `matrix.py` pins it for acquisition;
availability also verifies its complete linux/amd64 content. This remains an
approximate profile with no asserted judge `build`.

## Focal GCC 10.3 acquisition infrastructure, 2026-12-26

This is infrastructure for a future approximate UOJ profile. No bundled profile,
macro/probe snapshot, or generated A1/L1c inventory is added here. The snapshot
service [documents coverage starting after 2023-03-01](https://snapshot.ubuntu.com/);
a 2021 timestamp would not acquire the historical compiler.

Rechecked the following metadata on 2026-12-26. Downloaded both compressed
indexes and verified their SHA256 and byte count against the
[Release](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/Release)
(date: 2023-03-01 23:40:47 UTC):

| Snapshot index at `20230302T000000Z` | Compressed bytes | SHA256 |
| --- | ---: | --- |
| [focal-updates/main/amd64](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/main/binary-amd64/Packages.xz) | 2,385,980 | `435cf23db79b803a89047d33bae3c30aa968eeffecad3ff85756cb8124e3296c` |
| [focal-updates/universe/amd64](https://snapshot.ubuntu.com/ubuntu/20230302T000000Z/dists/focal-updates/universe/binary-amd64/Packages.xz) | 1,030,892 | `08f22656b8428b9566ac9a63ef8b3a96f50bac6b3bca3e08c11f73e952dbc86c` |

All six packages have version **`10.3.0-1ubuntu1~20.04`**.
Filenames are relative to the snapshot root:

| Package filename | Bytes | Package SHA256 |
| --- | ---: | --- |
| `pool/main/g/gcc-10/gcc-10-base_10.3.0-1ubuntu1~20.04_amd64.deb` | 20,172 | `df1d6ae46ff916976d6def5e131ede33419e7131e54b6953aa7e3ddce74ce2f2` |
| `pool/main/g/gcc-10/libgcc-10-dev_10.3.0-1ubuntu1~20.04_amd64.deb` | 2,341,528 | `57bf54ddd2ad2aa93e826b5f4f1f60d0ac25ec6f4346676fb1ed5087618920b6` |
| `pool/universe/g/gcc-10/cpp-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 8,609,576 | `19120dcc1e7c236cdf83b4b742191f1887ed9442aced85afdaf403448fdaf624` |
| `pool/universe/g/gcc-10/g++-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 9,802,528 | `2c0b696353669d30284883527e03e71d7e3690fc6296e0706cde89e273eb84cf` |
| `pool/universe/g/gcc-10/gcc-10_10.3.0-1ubuntu1~20.04_amd64.deb` | 17,498,996 | `45592dc9eb5857b3c611989ee6d92635e72568c8ef7b3e0b1413a554bb8908d7` |
| `pool/universe/g/gcc-10/libstdc++-10-dev_10.3.0-1ubuntu1~20.04_amd64.deb` | 1,759,452 | `755fa92e6390fa4bca74796b52ad738676d2e38a0e497f595d670491d424b69d` |

[Launchpad source publication 12504916](https://api.launchpad.net/1.0/ubuntu/+archive/primary/+sourcepub/12504916)
and [binary publication 161442250](https://api.launchpad.net/1.0/ubuntu/+archive/primary/+binarypub/161442250)
are the historical provenance references. This implementation rechecked indexes,
not installed compiler identity or package signatures. APT authenticates signed
metadata and package hashes at acquisition; drift availability independently
verifies index digests/sizes and downloads/hashes all exact packages in the
shared acquisition plan. The initial six-package plan was insufficient with
the later container runtime: the [closure repair](focal.md#focal-dependency-closure-repair-pr-174)
locks 36 packages, including the GCC runtimes and libc headers/runtime, with
additional Packages-index evidence. Other releases retain their nine-package
plans. There is no version fallback.

The [Docker Hub Ubuntu 20.04 tag API](https://hub.docker.com/v2/repositories/library/ubuntu/tags/20.04),
read again on 2026-12-26, returns index
`sha256:8feb4d8ca5354def3d8fce243717141ce31e2c428701f6682bd2fafe15388214`
and linux/amd64 child
`sha256:c664f8f86ed5a386b0a340d981b8f81714e21a8b9c73f658c4bea56aa179d54a`
(tag last updated 2025-04-09). `matrix.py` pins the index; all focal Docker runs
explicitly select linux/amd64. Availability verifies the index, amd64 child,
config and layers using the existing image checker. These identify acquisition
inputs, not UOJ's deployed build.

The container's original runtime packages differ from the 2023 snapshot; the
focal closure now explicitly requests and verifies the necessary GCC/libc
downgrades (see the repair above). The
acquisition smoke records the **entire actual installed package set**, compiler
banner/configuration/target, include search, libstdc++ date/release, glibc,
C++20 draft value, PIE and fortify macros in `out/focal/acquisition.json`.
The 36-package compiler dependency closure and snapshot are locked and verified;
other image/bootstrap packages remain recorded as evidence, without asserting
a judge runtime match.
