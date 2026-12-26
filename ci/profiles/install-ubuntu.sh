# SPDX-License-Identifier: GPL-3.0-or-later
# CI only on the Ubuntu amd64 release in the identity. No revision fallback.
set -euo pipefail
provenance=${1:?Pass the build identity, or snapshot_compiler when build is absent}
if [[ ! $provenance =~ ^package=ubuntu-([0-9]{2}\.[0-9]{2}):g\+\+-([1-9][0-9]*)=([0-9][A-Za-z0-9.+~]*-[A-Za-z0-9.+~]+)$ ]]; then
  echo "Unsupported Ubuntu compiler provenance: $provenance" >&2
  exit 1
fi
release=${BASH_REMATCH[1]}
major=${BASH_REMATCH[2]}
revision=${BASH_REMATCH[3]}
# This file is provided by the explicitly selected CI runner/container image.
. /etc/os-release
[[ $ID == ubuntu && $VERSION_ID == "$release" && $(dpkg --print-architecture) == amd64 ]] || {
  echo "Exact Ubuntu snapshot requires Ubuntu $release amd64" >&2; exit 1;
}
# Official Ubuntu job containers run as root and do not include sudo.
apt_command=(apt-get)
if (( EUID != 0 )); then apt_command=(sudo apt-get); fi
export DEBIAN_FRONTEND=noninteractive
# Restrict every APT operation to the recorded snapshot. Isolated source/list
# paths avoid live runner repositories and stale package indexes. APT still
# authenticates Ubuntu's signed Release and package hashes with its archive key.
read -r codename timestamp < <(python3 "$(dirname "$0")/ubuntu.py" "$release")
[[ -n $codename && $timestamp =~ ^[0-9]{8}T[0-9]{6}Z$ ]]
apt_work=$(mktemp -d "$PWD/.ubuntu-snapshot.XXXXXX")
trap 'rm -rf "$apt_work"' EXIT
chmod 755 "$apt_work"
mkdir -p "$apt_work/lists/partial"
cat > "$apt_work/sources.list" <<EOF
deb [check-valid-until=no signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$timestamp/ $codename main universe
deb [check-valid-until=no signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$timestamp/ $codename-updates main universe
deb [check-valid-until=no signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg] https://snapshot.ubuntu.com/ubuntu/$timestamp/ $codename-security main universe
EOF
apt_options=(-o "Dir::Etc::sourcelist=$apt_work/sources.list"
             -o 'Dir::Etc::sourceparts=-' -o "Dir::State::lists=$apt_work/lists")
install_options=()
if [[ $release == 20.04 ]]; then
  # The focal closure supplies exact versions, independently of image policy.
  mkdir "$apt_work/preferences.d"
  : > "$apt_work/preferences"
  apt_options+=(-o "Dir::Etc::preferences=$apt_work/preferences"
                -o "Dir::Etc::preferencesparts=$apt_work/preferences.d")
  install_options+=(--no-remove)
fi
"${apt_command[@]}" "${apt_options[@]}" update -qq
# Focal pins the complete compiler dependency closure, including co-versioned
# GCC runtimes and libc headers/runtime. Other releases retain their nine pins.
# Availability uses this same plan. A plan failure stops before APT install.
package_plan=$(python3 "$(dirname "$0")/ubuntu.py" "$release" --package-versions "$major" "$revision")
mapfile -t exact <<< "$package_plan"
for spec in "${exact[@]}"; do
  package=${spec%%=*}
  expected=${spec#*=}
  available=$(apt-cache "${apt_options[@]}" madison "$package")
  if ! awk -F '|' -v revision="$expected" '{gsub(/^[ \t]+|[ \t]+$/, "", $2); if ($2 == revision) found=1} END {exit !found}' <<< "$available"; then
    echo "Exact Ubuntu package unavailable in configured archive: $package=$expected (no fallback)" >&2
    exit 1
  fi
done
"${apt_command[@]}" "${apt_options[@]}" install -y --no-install-recommends --allow-downgrades "${install_options[@]}" "${exact[@]}"
for spec in "${exact[@]}"; do
  package=${spec%%=*}
  expected=${spec#*=}
  actual=$(dpkg-query -W -f='${Version}' "$package")
  [[ $actual == "$expected" ]] || { echo "Installed package differs: $package=$actual; expected $expected" >&2; exit 1; }
  if [[ $release == 20.04 ]]; then printf '%s=%s\n' "$package" "$actual"; fi
done
if [[ $release == 20.04 ]]; then
  actual=$(g++-10 -dumpfullversion)
  [[ $actual == 10.3.0 ]] || { echo "Wrong focal compiler: $actual; expected 10.3.0" >&2; exit 1; }
fi
# Metadata only: capture this actual spelling in the snapshot as well.
"g++-$major" -dumpfullversion -dumpversion
"g++-$major" -dumpmachine
