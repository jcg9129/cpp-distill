#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

usage() {
  echo 'Usage: ci/atl-sweep/sweep.sh <atl-dir> <distill> <out-dir> <judge>'
  echo 'Optional filter: set SWEEP_EXAMPLES to space-separated summary.tsv example names.'
  echo 'Measure plain, strip, nlm, compact and short variants; write summary.tsv, reports and logs.'
}

die() {
  echo "atl-sweep: $*" >&2
  exit 1
}

if [[ ${1:-} == -h || ${1:-} == --help ]]; then
  usage
  exit 0
fi
[[ $# -eq 4 ]] || { usage >&2; exit 1; }
atl=$(realpath -e -- "$1")
atl_native=$atl
if command -v cygpath > /dev/null 2>&1; then atl_native=$(cygpath -m "$atl"); fi
distill=$(realpath -e -- "$2")
[[ -d $atl/docs/examples && -d $atl/include ]] || die 'atl-dir must contain docs/examples and include'
[[ -x $distill ]] || die 'distill must be executable'
mkdir -p -- "$3"
out=$(realpath -e -- "$3")
judge=$4
sweep_python=${SWEEP_PYTHON:-python3}
# Use the worktree profile explicitly: a Release may embed an older profile.
# Capture status separately; process substitution would hide a failed assertion.
profile_config=$("$sweep_python" "$(dirname "$0")/profile.py" configuration "$judge") || die 'profile compiler preflight failed'
# Native Windows Python writes CRLF; keep each argv element free of CR.
profile_config=${profile_config//$'\r'/}
mapfile -t profile_args <<< "$profile_config"
check_compiler=${profile_args[0]}
profile_file=${profile_args[1]}
compiler_flags=("${profile_args[@]:2}")
limit_memory() {
  # MSYS/Git Bash cannot set the address-space limit for native PE processes.
  case "$OSTYPE" in msys*|cygwin*) ;; *) ulimit -v 2500000 ;; esac
}
normalize_output() {
  # Native Windows stdout uses CRLF even when the expected .out uses LF.
  case "$OSTYPE" in msys*|cygwin*) sed 's/\r$//' ;; *) cat ;; esac
}
summary="$out/summary.tsv"
printf 'example\tvariant\tdistill_exit\tartifact\trun_check\tbytes\tline_markers\tpruning_disabled\n' > "$summary"

mapfile -d '' -t examples < <(find "$atl/docs/examples" -type f -name '*.cpp' -print0 | LC_ALL=C sort -z)
[[ ${#examples[@]} -gt 0 ]] || die 'no examples found'
if [[ -n ${SWEEP_EXAMPLES:-} ]]; then
  read -r -a requested_examples <<< "$SWEEP_EXAMPLES"
  selected_examples=()
  matched_examples=()
  for index in "${!requested_examples[@]}"; do matched_examples[index]=false; done
  for src in "${examples[@]}"; do
    base=${src%.cpp}
    name=${base#"$atl/docs/examples/"}
    name=${name//\//-}
    for index in "${!requested_examples[@]}"; do
      if [[ $name == "${requested_examples[index]}" ]]; then
        selected_examples+=("$src")
        matched_examples[index]=true
        break
      fi
    done
  done
  for index in "${!requested_examples[@]}"; do
    [[ ${matched_examples[index]} == true ]] || die "requested example '${requested_examples[index]}' matches no example"
  done
  examples=("${selected_examples[@]}")
fi
variants=(plain strip nlm)
distill_help=$(timeout 5 "$distill" --help 2>&1 || true)
if [[ $distill_help == *--compact-whitespace* ]]; then
  variants+=(compact)
fi
if [[ $distill_help == *--shorten-names* ]]; then
  variants+=(short)
fi
failed=0
for src in "${examples[@]}"; do
  base=${src%.cpp}
  name=${base#"$atl/docs/examples/"}
  name=${name//\//-}
  for variant in "${variants[@]}"; do
    flags=()
    case "$variant" in
      strip) flags=(--strip-comments) ;;
      nlm) flags=(--strip-comments --no-line-markers) ;;
      short) flags=(--shorten-names) ;;
      compact) flags=(--strip-comments --no-line-markers --compact-whitespace) ;;
    esac
    mkdir -p -- "$out/$variant"
    report="$out/$variant/$name.rep"
    generated="$out/$variant/$name.cpp"
    binary="$out/$variant/$name.bin"
    case "$OSTYPE" in msys*|cygwin*) binary="$out/$variant/$name.exe" ;; esac
    log="$out/$variant/$name.log"
    # A failed invocation must not reuse an output from an earlier sweep.
    rm -f -- "$generated" "$binary"
    : > "$report"
    rc=0
    (
      limit_memory
      timeout 300 "$distill" "${flags[@]}" --judge "$profile_file" --report "$report" -o "$generated" \
        "$check_compiler" "${compiler_flags[0]}" -O2 -I"$atl/include" "$src"
    ) > "$log" 2>&1 || rc=$?

    # The verification mode in parentheses is not part of the artifact kind.
    kind=$(sed -n '1s/^distill: wrote \(pruned\|flat\|raw\) .*/\1/p' "$report")
    kind=${kind:--}
    reason=''
    baseline_failed=false
    if grep -q '^distill: nothing written' "$report" &&
       grep -qE '^baseline failed:|^baseline: .*failed' "$report"; then
      baseline_failed=true
      # The report repeats compiler stderr; prefer its first error, then the log.
      reason=$(grep -m1 'error:' "$report" || grep -m1 'error:' "$log" || true)
      if [[ -z $reason ]]; then
        reason=$(sed -n -E 's/^baseline failed: //p; s/^baseline: //p' "$report" | head -n 1 || true)
      fi
      reason="baseline failed: $reason"
    elif [[ $kind != pruned ]]; then
      reason=$(awk '/^pruning disabled:/ {sub(/\r$/, ""); if (!seen[$0]++) {printf "%s%s", separator, $0; separator="; "}}' "$report")
      if [[ -z $reason ]]; then
        reason=$(grep -m1 -E 'check compiler unavailable:|configuration .*: .*failed|flat rejected:|resolution disabled:|configuration selection deadline exceeded|no .*configuration' "$report" || true)
      fi
      if [[ -z $reason ]] && grep -q '^distill: nothing written' "$report"; then
        reason=$(grep -m1 'error:' "$report" || grep -m1 'error:' "$log" || true)
      fi
      if [[ -z $reason ]]; then
        # Retain a report diagnostic even for an unfamiliar Release format.
        reason=$(sed -n '/^[[:space:]]*$/d; /^distill: wrote /d; p' "$report" | head -n 1 || true)
      fi
      reason=${reason:-No pruning reason reported (see report and log)}
    fi
    reason=${reason//"$atl/"/}
    reason=${reason//"$atl_native/"/}
    reason=${reason//$'\t'/ }
    reason=${reason//$'\r'/}

    run_check=-
    if $baseline_failed; then
      : # No generated program to check: the original failed with this compiler.
    elif [[ -s $generated && -f $base.out ]]; then
      input=/dev/null
      if [[ -f $base.in ]]; then input="$base.in"; fi
      # Compile the flattened source on its own, without the atl include path.
      if (
        limit_memory
        timeout 300 "$check_compiler" "${compiler_flags[@]}" -o "$binary" "$generated"
      ) >> "$log" 2>&1 && (
        limit_memory
        timeout 60 "$binary" < "$input"
      ) 2>> "$log" | normalize_output | cmp -s - <(normalize_output < "$base.out"); then
        run_check=ok
      else
        run_check=FAIL
      fi
    elif [[ $rc -eq 0 ]]; then
      echo 'Missing generated source or expected .out file.' >> "$log"
      run_check=FAIL
    fi
    rm -f -- "$binary"

    bytes=0
    line_markers=0
    if [[ -f $generated ]]; then
      bytes=$(wc -c < "$generated")
      line_markers=$(grep -c '^#line' "$generated" || true)
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
      "$name" "$variant" "$rc" "$kind" "$run_check" "$bytes" "$line_markers" "$reason" >> "$summary"
    printf '%s [%s]: distill=%s artifact=%s run=%s bytes=%s\n' "$name" "$variant" "$rc" "$kind" "$run_check" "$bytes"
    if ! $baseline_failed && [[ $rc -ne 0 || $run_check == FAIL ]]; then failed=1; fi
  done
done

"$sweep_python" - "$summary" "$judge" "${variants[@]}" <<'PY'
import collections
import csv
import os
import statistics
import sys

with open(sys.argv[1], encoding='utf-8', newline='') as stream:
    rows = list(csv.DictReader(stream, delimiter='\t'))

lines = [
    f'### atl-cpp sweep ({sys.argv[2]})',
    '',
    '| Variant | Examples | Median bytes | Max bytes | < 65536 bytes | Pruned | Run FAILs |',
    '| --- | ---: | ---: | ---: | ---: | ---: | ---: |',
]
for variant in sys.argv[3:]:
    group = [row for row in rows if row['variant'] == variant]
    sizes = [int(row['bytes']) for row in group]
    lines.append(
        f'| {variant} | {len(group)} | {statistics.median(sizes)} | {max(sizes)} | '
        f'{sum(size < 65536 for size in sizes)} | '
        f'{sum(row["artifact"] == "pruned" for row in group)} | '
        f'{sum(row["run_check"] == "FAIL" for row in group)} |'
    )

if 'short' not in sys.argv[3:]:
    lines.extend(['', 'short: skipped (binary lacks --shorten-names)'])

if 'compact' not in sys.argv[3:]:
    lines.extend(['', 'compact: skipped (binary lacks --compact-whitespace)'])

baseline_failures = sum(row['pruning_disabled'].startswith('baseline failed: ') for row in rows)
failures = sum(int(row['distill_exit']) != 0 and not row['pruning_disabled'].startswith('baseline failed: ')
               for row in rows)
lines.extend(['', f'Original fails to build with the judge compiler: {baseline_failures}.',
              f'Distill non-zero exits: {failures}.', '', 'Pruning-disabled reasons (example/variant rows):', ''])
reasons = collections.Counter(row['pruning_disabled'] for row in rows if row['pruning_disabled'])
if reasons:
    lines.extend(['| Count | Pruning-disabled reasons |', '| ---: | --- |'])
    for reason, count in sorted(reasons.items(), key=lambda item: (-item[1], item[0])):
        escaped = reason.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('|', '&#124;')
        lines.append(f'| {count} | {escaped} |')
else:
    lines.append('None.')
markdown = '\n'.join(lines) + '\n'
print(markdown, end='')
if os.environ.get('GITHUB_STEP_SUMMARY'):
    with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf-8') as stream:
        stream.write(markdown)
PY

exit "$failed"
