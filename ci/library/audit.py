# SPDX-License-Identifier: GPL-3.0-or-later
"""Fail-closed, per-root textual library macro audit."""
from collections import deque
from functools import lru_cache
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.append(str(ROOT / 'ci/extensions'))
from generate import directive_text

VERSION = 5
NAME = r'[A-Za-z_][A-Za-z_0-9]*'
INTEGER = re.compile(r"(?:0[xX][0-9a-fA-F](?:'?[0-9a-fA-F])*|0[bB][01](?:'?[01])*|"
                     r"0(?:'?[0-7])*|[1-9](?:'?[0-9])*)"
                     r'(?:[uU](?:ll|LL|[lLzZ])?|(?:ll|LL|[lLzZ])[uU]?)?\Z')
STANDARD_MACROS = frozenset(n for n in (ROOT / 'data/names/standard-macros.txt').read_text().splitlines()
                            if n and not n.startswith('#'))


def library_macro(name):
    return name.startswith('__cpp_lib_') or name in STANDARD_MACROS


def root_macros(audit, root):
    """Expand optional capture-local sharing, without changing the evidence."""
    records = audit.get('root_records', [])
    if any(type(e) is int and not 0 <= e < len(records) for e in root['macros'].values()):
        raise ValueError('invalid library audit record reference')
    return {n: records[e] if type(e) is int else e for n, e in root['macros'].items()}


def compact_audit(audit):
    """Store identical per-name evidence once, with capture-local record IDs.

    IDs are opaque indexes, not content addresses: merge may reproject their
    unfiltered requirements under the complete matrix's trust rules.
    """
    records, indexes = [], {}
    for header, root in audit['roots'].items():
        shared = {}
        for name, entry in sorted(root_macros(audit, root).items()):
            key = hashlib.sha256(json.dumps(entry, sort_keys=True, separators=(',', ':')).encode()).digest()
            if key not in indexes:
                indexes[key] = len(records)
                records.append(entry)
            index = indexes[key]
            if records[index] != entry:
                raise ValueError('library audit record digest collision')
            shared[name] = index
        root['macros'] = shared
        audit['roots'][header] = root
    audit['root_records'] = records
    return audit


# Candidates, never unconditional exemptions: verify every reachable write.
PURE_CANDIDATES = frozenset({'_GLIBCXX_FLOAT_IS_IEEE_BINARY32',
                             '_GLIBCXX_DOUBLE_IS_IEEE_BINARY64'})
# C++ mode supplies no C version macro; the IEC type request is a user opt-in.
# Their source-entry absence is usable only when actually absent, not overridden,
# and not written anywhere in this root. The default-library Boolean prevents
# user changes before using the corresponding header facts.
DEFAULT_ABSENT_INPUTS = frozenset({'__STDC_VERSION__', '__STDC_WANT_IEC_60559_TYPES_EXT__'})
HEADER_TEST = re.compile(r'\b(__has_include(?:_next)?)\s*\(\s*(<[^>\n]+>|"[^"\n]+")\s*\)')


def header_test_key(predicate, operand, file):
    # Quote lookup and include_next depend on the search-relative source file.
    return predicate + '(' + operand + ')@' + file.split('/', 1)[1]


@lru_cache(maxsize=8192)
def condition_inputs(expression, file):
    tests = set()
    def replace(match):
        tests.add(header_test_key(*match.groups(), file))
        return '0'
    rest = HEADER_TEST.sub(replace, expression)
    return frozenset(tests | set(identifiers(rest)))


def apply_trust(audit, inputs):
    """Project stored SCC requirements using explicitly justified build facts.

    Retaining the unfiltered requirements makes cross-build revocation possible
    without reparsing headers or rerunning the per-root graph audit at merge.
    """
    audit['trusted_inputs'] = inputs
    projections, projected = {}, set()
    for header, root in audit['roots'].items():
        used = set()
        for name, entry in root_macros(audit, root).items():
            # Only referenced records stay alive across disk-backed root reads;
            # IDs of temporary expanded entries may be reused by Python.
            shared = type(root['macros'][name]) is int
            used.update(entry['requirements'])
            for record in [entry, *entry['pairs'].values()]:
                if shared and id(record) in projected:
                    continue
                if shared:
                    projected.add(id(record))
                key = tuple(record['requirements'])
                if key not in projections:
                    projections[key] = sorted(set(key) - inputs.keys())
                record['unrecognised'] = projections[key]
                record['independent'] = not projections[key]
        root['trusted_inputs'] = {n: rule for n, rule in inputs.items() if n in used}
        for name, requirements in root.get('condition_macros', {}).items():
            if not (set(requirements) - inputs.keys()):
                root['trusted_inputs'][name] = dict(rule='independent-library-macro', root=header)
        # Disk-backed roots return one decoded record, so persist its projection.
        audit['roots'][header] = root
    return audit


@lru_cache(maxsize=8192)
def identifiers(expression):
    # Header-name tokens are not identifiers. Keep the availability predicate
    # itself untrusted, even for a literal operand found on this machine.
    result, end = [], 0
    for match in re.finditer(r'\b(__has_include(?:_next)?)\s*\(', expression):
        if match.start() < end:
            continue
        result.append(expression[end:match.start()] + match[1])
        depth, end = 1, match.end()
        while end < len(expression) and depth:
            token = re.match(r'<[^>]*>|"(?:\\.|[^"\\])*"', expression[end:])
            if token:
                end += token.end()
                continue
            depth += (expression[end] == '(') - (expression[end] == ')')
            end += 1
        if depth:
            result.append(' <unparsed-condition> ')
    expression = ''.join(result) + expression[end:]
    expression = re.sub(r'\b(?:0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]*\b', '0', expression)
    names = set(re.findall(NAME, expression)) - {'defined'}
    rest = re.sub(NAME, '', expression)
    if re.search(r'[^\s0()!~+*/%<>=&|^?:,\-]', rest):
        names.add('<unparsed-condition>')
    return frozenset(names)


def negative(name):
    return r'!\s*defined\s*(?:\(\s*' + re.escape(name) + r'\s*\)|' + re.escape(name) + r'\b)'


def negative_only(name, conditions):
    # Do not erase a negative atom nested in a negated expression (including
    # previous elif/else tests). We deliberately accept only simple own tests.
    return all(name not in identifiers(c) or
               not re.search(r'!\s*\(', c) and name not in identifiers(re.sub(negative(name), '1', c))
               for c in conditions)


def own_guard(name, conditions):
    def conjunct(expression):
        expression = expression.strip()
        if name not in identifiers(expression):
            return True
        # Strip only parentheses enclosing the entire expression.
        while expression.startswith('(') and expression.endswith(')'):
            depth, closes = 0, None
            for i, c in enumerate(expression):
                depth += (c == '(') - (c == ')')
                if depth == 0:
                    closes = i
                    break
            if closes != len(expression) - 1:
                break
            expression = expression[1:-1].strip()
        if re.fullmatch(negative(name), expression):
            return True
        depth, parts, start = 0, [], 0
        for i, c in enumerate(expression):
            depth += (c == '(') - (c == ')')
            if depth == 0 and expression[i:i+2] == '||':
                return False
            if depth == 0 and expression[i:i+2] == '&&':
                parts.append(expression[start:i])
                start = i + 2
        return bool(parts) and all(conjunct(p) for p in parts + [expression[start:]])
    return (library_macro(name) or name.startswith('__glibcxx_')) and all(conjunct(c) for c in conditions)



def directives(text):
    cleaned = directive_text(text)
    cleaned = re.sub(r'(?:u8|u|U|L)?R"(?P<delimiter>[^\s()\\]{0,16})\(.*?\)(?P=delimiter)"',
                     '""', cleaned, flags=re.S)
    result = []
    for line in cleaned.splitlines():
        match = re.match(r'^\s*#\s*(' + NAME + r')\b(.*)', line)
        if match:
            result.append((match[1], match[2].strip()))
    return result


def wrapper_guards(instructions):
    """Match ifndef/define blocks with no alternative, including C wrappers.

    Keep the instruction positions: only writes at these positions can justify
    the guard, and only the corresponding negative test is exempted.
    """
    stack, candidates = [], {}
    for i, (op, body) in enumerate(instructions):
        if op in ('if', 'ifdef', 'ifndef'):
            # `#define G`, `#define G 1` or `#define G<blanks>1` (libstdc++
            # spells four guards with a tab): the same preprocessing tokens.
            candidate = (body if op == 'ifndef' and re.fullmatch(NAME, body)
                         and i + 1 < len(instructions) and instructions[i + 1][0] == 'define'
                         and re.fullmatch(re.escape(body) + r'(?:\s+1)?', instructions[i + 1][1])
                         else None)
            stack.append([i, candidate])
        elif op in ('else', 'elif', 'elifdef', 'elifndef') and stack:
            stack[-1][1] = None
        elif op == 'endif' and stack:
            start, candidate = stack.pop()
            if candidate:
                candidates[start] = candidate
    return candidates


def parse(text, file):
    instructions = directives(text)
    wrappers = wrapper_guards(instructions)
    stack, guard_stack, seen_else, writes, includes = [], [], [], [], []
    for i, (op, body) in enumerate(instructions):
        if op in ('if', 'ifdef', 'ifndef'):
            expression = body if op == 'if' else ('!' if op == 'ifndef' else '') + 'defined(' + body + ')'
            stack.append([expression])
            guard_stack.append(wrappers.get(i))
            seen_else.append(False)
        elif op in ('elif', 'elifdef', 'elifndef', 'else'):
            if not stack or seen_else[-1]:
                raise ValueError(file + ': unmatched ' + op)
            if op == 'else':
                seen_else[-1] = True
            else:
                stack[-1].append(body if op == 'elif' else ('!' if op == 'elifndef' else '') + 'defined(' + body + ')')
        elif op == 'endif':
            if not stack:
                raise ValueError(file + ': unmatched endif')
            stack.pop()
            guard_stack.pop()
            seen_else.pop()
        elif op in ('define', 'undef', 'include', 'include_next'):
            conditions = [('!(' + c + ')') if otherwise or i < len(branch) - 1 else c
                          for branch, otherwise in zip(stack, seen_else) for i, c in enumerate(branch)]
            deps = set().union(*(condition_inputs(c, file) for c in conditions)) if conditions else set()
            if op in ('define', 'undef'):
                match = re.fullmatch('(' + NAME + r')(.*)', body)
                if not match or (op == 'undef' and match[2].strip()):
                    raise ValueError(file + ': malformed macro write')
                name, value = match.groups()
                writes.append(dict(name=name, value=value.strip() if op == 'define' else None,
                                   function_like=op == 'define' and value.startswith('('),
                                   dependencies=sorted(deps - {name} if own_guard(name, conditions) else deps),
                                   conditions=conditions, file=file, guard_tests=[g for g in guard_stack if g],
                                   guard=wrappers.get(i - 1) if op == 'define' else None))
            else:
                includes.append((op, body, deps, conditions, [g for g in guard_stack if g]))
    if stack:
        raise ValueError(file + ': unterminated conditional')
    return writes, includes, set(wrappers.values())


def propagate(evidence, successors):
    """Union evidence to a fixed point, including every path and cycle."""
    pending = deque(name for name, values in evidence.items() if values)
    queued = set(pending)
    while pending:
        source = pending.popleft()
        queued.remove(source)
        for target in successors[source]:
            before = len(evidence[target])
            evidence[target].update(evidence[source])
            if len(evidence[target]) != before and target not in queued:
                pending.append(target)
                queued.add(target)


def dependency_expander(edges, seeds, grounded=frozenset()):
    """Expand once per SCC; cyclic request/value plumbing fails closed."""
    indices, low, stack, active, results = {}, {}, [], set(), {}
    def connect(name):
        indices[name] = low[name] = len(indices)
        stack.append(name)
        active.add(name)
        for dep in sorted(edges.get(name, ())):
            if dep not in indices:
                connect(dep)
                low[name] = min(low[name], low[dep])
            elif dep in active:
                low[name] = min(low[name], indices[dep])
        if low[name] != indices[name]:
            return
        members = set()
        while True:
            member = stack.pop()
            active.remove(member)
            members.add(member)
            if member == name:
                break
        common = set()
        for member in members:
            common.update(seeds.get(member, {member}))
            for dep in edges.get(member, ()):
                if dep not in members:
                    common.update(results[dep])
        if (len(members) > 1 or name in edges.get(name, ())) and not members <= grounded:
            common.update(members)
        for member in members:
            results[member] = common.copy()
    for name in sorted(edges):
        if name not in indices:
            connect(name)
    return lambda name: results.get(name, frozenset({name}))


def grounded_macros(start, includes, intrinsic, writers, invalid):
    """Prove include-induced cycles from an entry path and lexical definitions.

    A macro needs all its lexical/value prerequisites and a reachable writer.
    An include needs a reachable source and all macro conditions. Each event
    fires once. Thus an unconditional definition can unlock a later conditional
    include returning to its provider, but an unanchored macro cycle cannot
    bootstrap itself. External inputs stay in the SCC requirements regardless.
    """
    subscribers, remaining, ready, proven = {}, {}, deque(), set()
    def clause(event, requirements):
        remaining[event] = len(requirements)
        for prerequisite in requirements:
            subscribers.setdefault(prerequisite, []).append(event)
        if not requirements:
            ready.append(event)
    names = intrinsic.keys()
    for name, deps in intrinsic.items():
        if name not in invalid:
            clause(('lexical', name), {('macro', n) for n in deps & names})
    for file, targets in includes.items():
        for i, (target, deps) in enumerate(targets):
            clause(('include', file, i, target), {('file', file)} | {('macro', n) for n in deps & names})
    ready.append(('file', start))
    emitted, lexical, available = set(), set(), set()
    def maybe(name):
        if name in lexical and name in available:
            ready.append(('macro', name))
    while ready:
        event = ready.popleft()
        if event in emitted:
            continue
        emitted.add(event)
        kind, name, *_ = event
        if kind == 'file':
            for macro in writers.get(name, ()):
                available.add(macro)
                maybe(macro)
        elif kind == 'lexical':
            lexical.add(name)
            maybe(name)
        elif kind == 'include':
            ready.append(('file', event[3]))
        elif kind == 'macro':
            proven.add(name)
        for dependent in subscribers.get(event, ()):
            remaining[dependent] -= 1
            if not remaining[dependent]:
                ready.append(dependent)
    return proven


def reset_prefix(ws, *, require_coverage=True):
    """A file-local reset followed by definitions on every reset path.

    This proof is independent of writer-file order. A C++ forwarding header
    may add a fallback definition without making the C header's reset a final
    undef. Resolve complementary lexical branch atoms, never evaluate a user
    configuration expression or discard a dependency.
    """
    first = next((i for i, w in enumerate(ws) if w['value'] is not None), len(ws))
    if not (0 < first < len(ws)) or any(w['value'] is None for w in ws[first:]):
        return 0
    if not require_coverage:
        # The established sole-writer rule licenses only observed positive
        # pairs: a value cannot survive this file except through its audited
        # definitions. With another writer, a surviving earlier value could
        # instead be erased on an uncovered reset path, so coverage is needed.
        return first
    for reset in ws[:first]:
        prefix = set(reset['conditions'])
        cubes = {frozenset(set(w['conditions']) - prefix) for w in ws[first:]
                 if prefix <= set(w['conditions'])}
        # A || !A covers the enclosing path. Keep the proof deliberately
        # syntactic and bounded; complicated conditions simply fail closed.
        while frozenset() not in cubes:
            added = set()
            for cube in cubes:
                for atom in cube:
                    opposite = atom[2:-1] if atom.startswith('!(') and atom.endswith(')') else '!(' + atom + ')'
                    other = (cube - {atom}) | {opposite}
                    if other in cubes:
                        added.add(cube - {atom})
            added -= cubes
            if not added or len(cubes) + len(added) > 256:
                return 0
            cubes.update(added)
    return first


UNDEFINED = ('undef',)
EXPRESSION_TOKEN = re.compile(r"\s*(?:(?P<number>\.?[0-9](?:[eEpP][+-]|'?[0-9A-Za-z_.])*)|(?P<name>" + NAME +
                              r")|(?P<char>'(?:\\.|[^'\\])*')|(?P<op>\|\||&&|==|!=|<=|>=|<<|>>|[-+*/%<>&|^!~?:,()]))")
INTMAX = 1 << 63


def holds(value):
    return value is not None and value != 0


def integer_value(token):
    """Signed value of a preprocessing integer literal, else None (unsupported)."""
    if not INTEGER.fullmatch(token) or re.search('[uU]', token):
        return None  # Unsigned arithmetic is not modelled: fail closed.
    digits = re.sub(r'(?:ll|LL|[lLzZ])\Z', '', token).replace("'", '')
    if digits[:2] in ('0x', '0X'):
        value = int(digits[2:], 16)
    elif digits[:2] in ('0b', '0B'):
        value = int(digits[2:], 2)
    elif digits.startswith('0'):
        value = int(digits, 8)
    else:
        value = int(digits)
    return value if value < INTMAX else None


SPECIAL_NAMES = frozenset({'true', 'false', 'defined', '__has_include', '__has_include_next',
                           '__has_builtin', '__has_attribute', '__has_cpp_attribute', '__has_feature',
                           '__has_extension'})


def evaluate(expression, lookup, macros=frozenset()):
    """`#if` evaluation: an int when proven, else None. Fails closed.

    lookup(name) returns UNDEFINED, ('def', value-or-None) or None (unknown).
    Any operand that is not proven poisons the **whole** expression, so no
    short-circuit can turn it into a proven value: GCC expands macros before
    parsing, and an unknown replacement can change precedence. This covers
    identifiers without a proven integer value (including defined macros with
    other replacements), `defined` of a name with unproven definedness, calls
    such as `__has_include(...)`/`__has_builtin(...)` or function-like macros,
    character literals, unsigned or out-of-range literals (all accepted values
    are signed intmax_t, so no signed/unsigned mixing can occur), overflow,
    division by zero, and `?:` or `,`. Names given special meaning here
    (`true`, `false`, `defined`, `__has_*`) are unknown when `macros` says a
    header or the command line may define them: GCC replaces macros first.
    """
    tokens, position = [], 0
    while position < len(expression):
        match = EXPRESSION_TOKEN.match(expression, position)
        if not match:
            if expression[position:].strip():
                return None
            break
        position = match.end()
        kind = match.lastgroup
        if kind == 'char' or kind == 'op' and match[kind] in ('?', ':', ','):
            return None
        if kind == 'name' and match[kind] in SPECIAL_NAMES and match[kind] in macros:
            return None
        tokens.append((kind, match[kind]))
    tokens.append(('end', None))
    index, poisoned = 0, [False]

    def unknown():
        poisoned[0] = True
        return 0

    def peek():
        return tokens[index]

    def take(expected=None):
        nonlocal index
        token = tokens[index]
        if expected is not None and token[1] != expected:
            raise ValueError
        index += 1
        return token

    def checked(value):
        return value if -INTMAX <= value < INTMAX else unknown()

    def primary():
        kind, text = take()
        if kind == 'number':
            value = integer_value(text)
            return unknown() if value is None else value
        if kind == 'op' and text == '(':
            value = logical_or()
            take(')')
            return value
        if kind == 'op' and text in ('!', '~', '-', '+'):
            value = primary()
            return checked({'!': int(not value), '~': ~value, '-': -value, '+': value}[text])
        if kind != 'name':
            raise ValueError
        if text == 'defined':
            parenthesized = peek()[1] == '('
            if parenthesized:
                take('(')
            kind, name = take()
            if kind != 'name':
                raise ValueError
            if parenthesized:
                take(')')
            state = lookup(name)
            return unknown() if state is None else int(state != UNDEFINED)
        if peek()[1] == '(':
            return unknown()  # a call: its expansion is not modelled
        if text in ('true', 'false'):
            return int(text == 'true')
        state = lookup(text)
        if state is None or state != UNDEFINED and state[1] is None:
            return unknown()
        return 0 if state == UNDEFINED else state[1]

    def binary(operators, operand):
        def parse():
            left = operand()
            while peek()[0] == 'op' and peek()[1] in operators:
                operator = take()[1]
                right = operand()
                left = arithmetic(operator, left, right)
            return left
        return parse

    def arithmetic(operator, left, right):
        if operator in ('/', '%'):
            if right == 0:
                return unknown()
            quotient = abs(left) // abs(right) * (1 if (left < 0) == (right < 0) else -1)
            return checked(quotient if operator == '/' else left - right * quotient)
        if operator in ('<<', '>>'):
            if not 0 <= right < 63 or left < 0:
                return unknown()
            return checked(left << right if operator == '<<' else left >> right)
        return checked({'*': lambda: left * right, '+': lambda: left + right, '-': lambda: left - right,
                        '<': lambda: int(left < right), '>': lambda: int(left > right),
                        '<=': lambda: int(left <= right), '>=': lambda: int(left >= right),
                        '==': lambda: int(left == right), '!=': lambda: int(left != right),
                        '&': lambda: left & right, '^': lambda: left ^ right,
                        '|': lambda: left | right,
                        '&&': lambda: int(bool(left) and bool(right)),
                        '||': lambda: int(bool(left) or bool(right))}[operator]())

    multiplicative = binary(('*', '/', '%'), primary)
    additive = binary(('+', '-'), multiplicative)
    shift = binary(('<<', '>>'), additive)
    relational = binary(('<', '>', '<=', '>='), shift)
    equality = binary(('==', '!='), relational)
    bit_and = binary(('&',), equality)
    bit_xor = binary(('^',), bit_and)
    bit_or = binary(('|',), bit_xor)
    logical_and = binary(('&&',), bit_or)
    logical_or = binary(('||',), logical_and)

    try:
        value = logical_or()
        if peek()[0] != 'end' or poisoned[0]:
            return None
        return value
    except (ValueError, IndexError):
        return None


def structure(text):
    """Directive events with their enclosing conditional levels, or None.

    A level is (start, branch, conditions, wrapper): the index of its `#if`,
    the branch number, the tests that hold inside that branch (negated earlier
    tests included) and the wrapper guard name of an unconditional
    `#ifndef G` / `#define G` block.

    Conditional directives are events too, in order: ('if', (test, wrapper)),
    ('elif', test), ('else', None) and ('endif', None), each with the levels
    enclosing its group, so a simulation can decide every group once, when it
    is reached.
    """
    instructions = directives(text)
    wrappers = wrapper_guards(instructions)
    stack, events = [], []

    def levels():
        result = []
        for start, branches, otherwise, wrapper in stack:
            tests = ['!(' + c + ')' for c in branches] if otherwise else \
                    ['!(' + c + ')' for c in branches[:-1]] + [branches[-1]]
            result.append((start, len(branches) - 1 + otherwise, tuple(tests), wrapper))
        return tuple(result)

    for i, (op, body) in enumerate(instructions):
        if op in ('if', 'ifdef', 'ifndef'):
            expression = body if op == 'if' else ('!' if op == 'ifndef' else '') + 'defined(' + body + ')'
            events.append((i, 'if', (expression, wrappers.get(i)), levels()))
            stack.append([i, [expression], False, wrappers.get(i)])
        elif op in ('elif', 'elifdef', 'elifndef', 'else'):
            if not stack or stack[-1][2]:
                return None
            frame = stack.pop()
            events.append((i, 'else' if op == 'else' else 'elif', None if op == 'else' else
                           body if op == 'elif' else ('!' if op == 'elifndef' else '') + 'defined(' + body + ')',
                           levels()))
            stack.append(frame)
            if op == 'else':
                stack[-1][2] = True
            else:
                stack[-1][1].append(events[-1][2])
        elif op == 'endif':
            if not stack:
                return None
            stack.pop()
            events.append((i, 'endif', None, levels()))
        elif op in ('define', 'undef', 'include', 'include_next', 'pragma'):
            events.append((i, op, body, levels()))
    return None if stack else events


STACK_PRAGMA = r'\s*(push_macro|pop_macro)\s*\(\s*"(' + NAME + r')"\s*\)\s*'


def stack_pragmas(text):
    """(names, problems): macro-stack pragma targets in one file.

    Logical lines (after splicing, without comments) are scanned. Recognised:
    direct `#pragma push_macro("N")`/`pop_macro("N")` and `_Pragma` with one
    string-literal operand of that form; N is recorded. A `_Pragma` whose
    operand is another string literal is harmless. A stringizing wrapper,
    `#define W(p) ... _Pragma(#p)`, is bounded: stringizing does not expand
    its argument, and any argument reaching it (directly or forwarded and
    expanded through other wrappers) can spell push_macro/pop_macro only
    through text that the build-wide check below rejects, or by token
    pasting, which A9 excludes (user decision 2026-12-04). Every other
    `_Pragma` operand, and the text push_macro/pop_macro anywhere outside the
    recognised forms (identifiers, strings, macro bodies, arguments), is a
    problem: the stack effects of the build are then unbounded.
    """
    # Every textual check runs on spliced text: `push_ma\\<newline>cro` or
    # `_Pra\\<newline>gma` must not hide a pragma. Trigraphs (`??/` as a
    # backslash) are not decoded: GCC ignores them in gnu++ modes, and C++17
    # removed them, so the C++23 profile builds never see them.
    spliced = directive_text(text)
    names, problems, kept = set(), [], []
    if 'push_macro' not in spliced and 'pop_macro' not in spliced and '_Pragma' not in spliced:
        return names, problems
    for line in spliced.splitlines():
        match = re.fullmatch(r'\s*#\s*pragma\s' + STACK_PRAGMA, line)
        if match:
            names.add(match[2])
            continue
        kept.append(line)
    literal = r'L?"(?:\\.|[^"\\\n])*"'
    for index, line in enumerate(kept):
        if '_Pragma' not in line:
            continue
        define = re.match(r'\s*#\s*define\s+' + NAME + r'\(([^)]*)\)', line)
        params = {q.strip() for q in define[1].split(',')} if define else set()
        if '...' in params:
            params.add('__VA_ARGS__')

        def operator(match):
            operand = match[1]
            if operand is None:
                problems.append('unbounded _Pragma: ' + match[0][:80])
            elif operand.startswith('#'):
                if operand[1:].strip() not in params:
                    problems.append('unbounded _Pragma: ' + match[0][:80])
            else:
                body = re.sub(r'\\(["\\])', r'\1', operand[operand.index('"') + 1:-1])
                stack = re.fullmatch(STACK_PRAGMA, body)
                if stack:
                    names.add(stack[2])
                elif 'push_macro' in body or 'pop_macro' in body:
                    problems.append('unbounded _Pragma: ' + match[0][:80])
            return ' '

        rest = re.sub(r'\b_Pragma\b(?:\s*\(\s*(' + literal + r'|#\s*' + NAME + r')\s*\)|[^\n]*)',
                      operator, line)
        kept[index] = rest
    for line in kept:
        if 'push_macro' in line or 'pop_macro' in line:
            problems.append('unbounded macro-stack text: ' + line.strip()[:80])
    return names, problems


class Witnesses:
    """Positive-pair witnesses (form A) on one build's parsed header set.

    Every proof here is root-independent and fails closed. Files are
    identified by content: identical contents may be one physical file
    (symlinks, `#pragma once` content comparison), so reachability and
    per-spelling resolution are checked over all keys of a content.
    """
    # Trusted inputs a witness may read. Their writer must also be complete at
    # the read, and the name stays a requirement that apply_trust can revoke.
    TIMED_TRUSTED = frozenset({'_GLIBCXX_HOSTED'})

    def __init__(self, files, writes, guards, resolve, predefines, blocked, compiler_inputs, unparsed):
        self.files, self.writes, self.guards, self.resolve = files, writes, guards, resolve
        self.predefines, self.blocked = predefines, set(blocked)
        ids = {}
        self.content = {k: ids.setdefault(files[k], len(ids)) for k in sorted(files)}
        self.keys = {}
        for key in sorted(files):
            self.keys.setdefault(self.content[key], []).append(key)
        self.unparsed_names = set()
        for file in unparsed:
            # Spliced, so a name split by backslash-newline is still seen.
            self.unparsed_names.update(re.findall(NAME, directive_text(files[file])))
        written = {n for n, ws in writes.items() if ws}
        self.stable = set(compiler_inputs) - written - self.unparsed_names
        # Names a header or the command line may define as macros.
        self.macros = frozenset(written | self.unparsed_names | set(predefines) | set(blocked))
        # Names a macro-stack pragma may restore. Any stack pragma whose name
        # cannot be bounded disables every witness of this build.
        self.stacked, self.unbounded = set(), []
        # No raw-text prefilter: stack_pragmas filters after line splicing.
        for cid, keys in sorted(self.keys.items()):
            names, problems = stack_pragmas(files[keys[0]])
            self.stacked |= names
            self.unbounded += [keys[0] + ': ' + problem for problem in problems]
        self._structure, self._targets, self._always, self._closure = {}, {}, {}, {}
        self._completed, self._settled, self._edges = {}, {}, {}
        self._compiler, self._found, self._reach = {}, {}, None

    def evaluate(self, expression, lookup):
        return evaluate(expression, lookup, self.macros)

    # ---- lexical structure and include resolution
    def events(self, cid):
        if cid not in self._structure:
            text = self.files[self.keys[cid][0]]
            try:
                self._structure[cid] = structure(text)
            except ValueError:
                self._structure[cid] = None
        return self._structure[cid]

    def targets(self, key):
        """{event index: target key or None}; WILD marks a computed include."""
        if key not in self._targets:
            result, events = {}, self.events(self.content[key])
            for i, op, body, _ in events or ():
                if op in ('include', 'include_next'):
                    match = re.fullmatch(r'(?:<([^>\n]+)>|"([^"\n]+)")', body)
                    spelling = match and (match[1] or match[2])
                    if not match or spelling.startswith('/') or re.match(r'^[A-Za-z]:', spelling):
                        result[i] = 'WILD'
                    else:
                        result[i] = self.resolve(spelling, key, op, bool(match[2]))
            self._targets[key] = result
        return self._targets[key]

    def target_content(self, cid, index):
        """Target content of include `index` for every spelling of cid, or None."""
        found = {self.targets(key).get(index) for key in self.keys[cid]}
        found = {t if t in (None, 'WILD') else self.content[t] for t in found}
        return found.pop() if len(found) == 1 and not found & {None, 'WILD'} else None

    def wrapper(self, cid, guard):
        """A verified guard written by exactly one wrapper define of this content."""
        return (guard in self.guards and
                sum(op == 'define' and re.match(re.escape(guard) + r'\b', body) is not None
                    for _, op, body, _ in self.events(cid)) == 1)

    # ---- include-graph reachability over contents (fail closed on WILD)
    def reaches(self, source, target):
        if self._reach is None:
            successors, wild = {}, set()
            for key in self.files:
                cid = self.content[key]
                successors.setdefault(cid, set())
                if self.events(cid) is None:
                    wild.add(cid)
                for t in self.targets(key).values():
                    if t == 'WILD':
                        wild.add(cid)
                    elif t is not None:
                        successors[cid].add(self.content[t])
            # Tarjan's SCCs (iterative), then descendant bitsets in reverse topological order.
            index, low, on, stack, component, order, counter = {}, {}, set(), [], {}, [], [0]
            for root in successors:
                if root in index:
                    continue
                work = [(root, iter(sorted(successors[root])))]
                index[root] = low[root] = counter[0]; counter[0] += 1
                stack.append(root); on.add(root)
                while work:
                    node, children = work[-1]
                    child = next(children, None)
                    if child is not None:
                        if child not in index:
                            index[child] = low[child] = counter[0]; counter[0] += 1
                            stack.append(child); on.add(child)
                            work.append((child, iter(sorted(successors[child]))))
                        elif child in on:
                            low[node] = min(low[node], index[child])
                        continue
                    work.pop()
                    if work:
                        low[work[-1][0]] = min(low[work[-1][0]], low[node])
                    if low[node] == index[node]:
                        number = len(order)
                        members = []
                        while True:
                            member = stack.pop(); on.discard(member)
                            component[member] = number
                            members.append(member)
                            if member == node:
                                break
                        order.append(members)
            everything = (1 << len(order)) - 1
            descendants = []
            for number, members in enumerate(order):  # children complete first
                bits = 1 << number
                for member in members:
                    if member in wild:
                        bits = everything
                    for child in successors[member]:
                        if component[child] != number:
                            bits |= descendants[component[child]]
                descendants.append(bits)
            self._reach = component, descendants
        component, descendants = self._reach
        return source == target or bool(descendants[component[source]] >> component[target] & 1)

    def cyclic(self, cid):
        return self.events(cid) is None or any(
            t == 'WILD' or self.reaches(self.content[t], cid)
            for key in self.keys[cid] for t in self.targets(key).values() if t is not None)

    # ---- values
    def compiler(self, name, seen=frozenset()):
        """State of a stable compiler input: never written by any header."""
        if name not in self.stable:
            return None
        if not isinstance(self.predefines, dict):
            return ('def', None) if name in self.predefines else (None if name == '__cplusplus' else UNDEFINED)
        if name not in self.predefines:
            return None if name == '__cplusplus' else UNDEFINED
        key = (name, seen)
        if key not in self._compiler:
            match = re.fullmatch(r'#define ' + re.escape(name) + r' (.*)', self.predefines[name])
            value = None
            # Only replacements that behave as one signed operand wherever
            # they are substituted: N, -N, (N), (-N) or another stable input.
            literal = match and re.fullmatch(r'\(?\s*(-?)\s*([0-9][0-9A-Za-z\']*)\s*\)?', match[1])
            if literal and (match[1].startswith('(') == match[1].endswith(')')):
                value = integer_value(literal[2])
                if value is not None and literal[1]:
                    value = -value
            elif match and re.fullmatch(NAME, match[1]) and name not in seen and len(seen) < 8:
                state = self.compiler(match[1], seen | {name})
                value = state[1] if state and state != UNDEFINED else None
            self._compiler[key] = ('def', value)
        return self._compiler[key]

    def simulate(self, cid, name, lookup_at, first, state, alias=None):
        """Apply this content's writes of name for one processing of its body.

        Conditional directives run strictly in order with a group stack: each
        test is evaluated once, when reached, against the state at that point,
        and later writes never reopen or close an already decided group.
        Verified wrapper groups are entered exactly at the first processing.
        Returns (determined, state); state is UNDEFINED or ('def', value, literal).
        """
        # Each group: [active, an earlier branch was taken, enclosing active],
        # each True, False or None (undecided). Undecided groups are harmless
        # unless a write of the name lies in them.
        groups = []

        def test(expression, index, levels):
            def lookup(n):
                return state if n == name else lookup_at(n, cid, index, levels)
            return self.evaluate(expression, lookup)

        for i, op, body, levels in self.events(cid):
            flags = [g[0] for g in groups]
            enclosing = False if False in flags else None if None in flags else True
            if op == 'if':
                expression, wrapper = body
                if enclosing is not True:
                    groups.append([enclosing, None if enclosing is None else True, enclosing])
                    continue
                if wrapper and self.wrapper(cid, wrapper):
                    value = int(first)
                else:
                    value = test(expression, i, levels)
                decided = None if value is None else bool(value)
                groups.append([decided, decided, True])
            elif op in ('elif', 'else'):
                group = groups[-1]
                if group[2] is not True or group[1] is not False:
                    # Not reached, already taken, or undecided.
                    group[0] = False if group[2] is False or group[1] is True else None
                    continue
                value = 1 if op == 'else' else test(body, i, levels)
                group[0] = group[1] = None if value is None else bool(value)
            elif op == 'endif':
                groups.pop()
            elif op in ('define', 'undef') and enclosing is not False and \
                    re.match(re.escape(name) + r'(?![A-Za-z_0-9])', body):
                if enclosing is None:
                    return False, None
                value = body[len(name):].strip()
                if op == 'undef':
                    state = UNDEFINED
                elif alias is not None and value == alias[0]:
                    state = ('def', alias[1], value)
                else:
                    number = integer_value(value) if INTEGER.fullmatch(value) else None
                    if number is None:
                        return False, None
                    state = ('def', number, value)
        return True, state

    def settled(self, name):
        """(writer content, final state) of a support macro with one value, or None.

        Every write of the name in the whole build is an object-like integer
        literal in one content whose own conditions read only stable compiler
        inputs (or the name itself); no header undefines it; its final state
        is a fixed point of re-entry. `_GLIBCXX_HOSTED` may instead alias one
        stable compiler input, since its value is the trusted input itself.
        """
        if name in self._settled:
            return self._settled[name]
        result = None
        ws = self.writes.get(name, [])
        if (re.match(r'__|_[A-Z]', name) and ws and name not in self.blocked and name not in self.predefines
                and name not in self.stable and name not in self.stacked and name not in self.unparsed_names
                and all(w['value'] is not None and not w['function_like'] for w in ws)
                and len({self.content[w['file']] for w in ws}) == 1):
            cid = self.content[ws[0]['file']]
            aliases = {w['value'] for w in ws if not INTEGER.fullmatch(w['value'])}
            alias = None
            if aliases and name in self.TIMED_TRUSTED and len(aliases) == 1:
                body = next(iter(aliases))
                state = self.compiler(body) if re.fullmatch(NAME, body) else None
                if state and state != UNDEFINED and state[1] is not None:
                    alias = (body, state[1])
            if (not aliases or alias) and not self.cyclic(cid):
                def lookup_at(n, *_):
                    return self.compiler(n)
                ok, first = self.simulate(cid, name, lookup_at, True, UNDEFINED, alias)
                if ok and self.simulate(cid, name, lookup_at, False, first, alias) == (True, first):
                    result = (cid, first)
        self._settled[name] = result
        return result

    # ---- completion: contents completely processed before a point
    def always_edges(self, cid):
        """Includes executed at the first processing of every spelling of cid."""
        if cid not in self._always:
            result = []
            for i, op, _, levels in self.events(cid) or ():
                if op in ('include', 'include_next') and all(
                        (wrapper and self.wrapper(cid, wrapper)) or
                        all(holds(self.evaluate(t, self.compiler)) for t in tests)
                        for _, _, tests, wrapper in levels):
                    target = self.target_content(cid, i)
                    if target is not None:
                        result.append(target)
            self._always[cid] = result
        return self._always[cid]

    def closure(self, cid):
        if cid not in self._closure:
            seen, pending = set(), [cid]
            while pending:
                c = pending.pop()
                if c not in seen:
                    seen.add(c)
                    pending.extend(self.always_edges(c))
            self._closure[cid] = frozenset(seen)
        return self._closure[cid]

    def completed(self, cid, index, prefix):
        """Contents certainly processed completely before event `index` of cid.

        An include lexically earlier in the same entry (sharing the reader's
        enclosing branches, other levels wrapper guards or provably true)
        whose target cannot reach cid: the target is then entered now or was
        entered earlier, and it cannot be on the include stack at the read.
        """
        shape = tuple((s, b) for s, b, _, _ in prefix)
        key = (cid, index, shape)
        if key not in self._completed:
            result = set()
            for i, op, _, levels in self.events(cid) or ():
                if i >= index or op not in ('include', 'include_next'):
                    continue
                shared = 0
                while shared < min(len(levels), len(shape)) and levels[shared][:2] == shape[shared]:
                    shared += 1
                if not all((wrapper and self.wrapper(cid, wrapper)) or
                           all(holds(self.evaluate(t, self.compiler)) for t in tests)
                           for _, _, tests, wrapper in levels[shared:]):
                    continue
                target = self.target_content(cid, i)
                if target is not None and not self.reaches(target, cid):
                    result |= self.closure(target)
            self._completed[key] = frozenset(result)
        return self._completed[key]

    def reader(self, used):
        """lookup_at for chain edges and target writes: stable inputs, settled
        support macros and timed trusted inputs whose writer is complete."""
        def lookup_at(name, cid, index, prefix):
            state = self.compiler(name)
            if state is not None:
                return state
            settled = self.settled(name)
            if settled and settled[0] in self.completed(cid, index, prefix):
                used.add(name)
                return settled[1][:2]
            return None
        return lookup_at

    def executable(self, cid):
        """[(event index, target content, names read)] for includes taken at the
        first processing of every spelling of cid, in every configuration."""
        if cid not in self._edges:
            result = []
            for i, op, _, levels in self.events(cid) or ():
                if op not in ('include', 'include_next'):
                    continue
                used, ok = set(), True
                lookup_at = self.reader(used)
                for depth, (start, _, tests, wrapper) in enumerate(levels):
                    if wrapper and self.wrapper(cid, wrapper):
                        continue
                    if not all(holds(self.evaluate(t, lambda n: lookup_at(n, cid, start, levels[:depth])))
                               for t in tests):
                        ok = False
                        break
                target = self.target_content(cid, i) if ok else None
                if target is not None:
                    result.append((i, target, frozenset(used)))
            self._edges[cid] = result
        return self._edges[cid]

    def target(self, cid, name, prior=None):
        """(literal, names read) after processing this content's writes of name.

        The name starts undefined or, when prior is a literal, possibly already
        defined as prior by another header; the result must not depend on it.
        """
        key = (cid, name, prior)
        if key not in self._found:
            result = None
            events = self.events(cid)
            if events is not None and not self.cyclic(cid) and name not in self.stacked:
                used = set()
                lookup_at = self.reader(used)
                ok, first = self.simulate(cid, name, lookup_at, True, UNDEFINED)
                again = self.simulate(cid, name, lookup_at, False, first) if ok else (False, None)
                if ok and again == (True, first) and first != UNDEFINED:
                    result = (first[2], frozenset(used))
                if result and prior is not None:
                    state = ('def', integer_value(prior), prior)
                    if self.simulate(cid, name, lookup_at, True, state) != (True, first):
                        result = None
            self._found[key] = result
        return self._found[key]

    def prove(self, start, writes, name, value):
        """Witness for (start, name, value), or None; writes are all reachable writes.

        Every write of the name in the whole build (any header may be included
        first) must be the same object-like literal, with no undef or macro
        stack pragma, so each admitted prior state is undefined or value.
        """
        everywhere = self.writes.get(name, [])
        if self.unbounded:
            return None
        if (name in self.blocked or name in self.predefines or not writes or name in self.unparsed_names
                or name in self.stacked or integer_value(value) is None
                or any(w['value'] != value or w['function_like'] for w in everywhere)):
            return None
        contents = {self.content[w['file']] for w in writes}
        if len(contents) != 1:
            return None
        cid = contents.pop()
        found = self.target(cid, name, value)
        if found is None or found[0] != value:
            return None
        # Breadth-first executable chain over spellings, edges proven per content.
        parents, pending = {start: None}, deque([start])
        while pending:
            key = pending.popleft()
            if self.content[key] == cid:
                chain, used = [], set(found[1])
                while key is not None:
                    chain.append(key)
                    parent = parents[key]
                    if parent is not None:
                        used |= parent[1]
                    key = parent and parent[0]
                chain.reverse()
                return dict(chain=chain,
                            settled={n: self.keys[self.settled(n)[0]][0] for n in sorted(used)},
                            trusted=sorted(used & self.TIMED_TRUSTED))
            for i, target, used in self.executable(self.content[key]):
                actual = self.targets(key).get(i)
                if actual not in (None, 'WILD') and actual not in parents:
                    parents[actual] = (key, used)
                    pending.append(actual)
        return None


def classify(files, predefines, blocked=frozenset(), *, roots=None, trusted_inputs=None,
             integer_names=None):
    """Audit fresh TUs rooted at the requested search-relative header spellings.

    Literal edges follow compiler search order, including quote and include_next
    rules. All lexical branches participate. Unresolved literals are unavailable
    in the recorded closure; computed operands and malformed reachable files
    taint the entire root, including absence claims. Other roots cannot taint it.
    """
    parsed, unparsed = {}, {}
    for file, text in sorted(files.items()):
        try:
            parsed[file] = parse(text, file)
        except ValueError as error:
            unparsed[file] = str(error)
            parsed[file] = ([], [(op, body, {'<unparsed-file:' + file + '>'}, None, [])
                                for op, body in directives(text)
                                if op in ('include', 'include_next')], set())
    writes = {}
    file_writes = {f: ws for f, (ws, _, _) in parsed.items()}
    for ws, _, _ in parsed.values():
        for w in ws:
            writes.setdefault(w['name'], []).append(w)
    for file in unparsed:
        for name in re.findall(NAME, files[file]):
            if library_macro(name):
                writes.setdefault(name, [])
    # Function-like writes are evidence against a previously object-like name,
    # but function-only standard names do not enter the captured universe.
    targets = {n for n, ws in writes.items() if library_macro(n) and
               (n.startswith('__cpp_lib_') or any(w['value'] is not None and not w['function_like'] for w in ws))}
    omitted = set()
    if integer_names is not None:
        # Names with no observed integer cannot add a positive header fact.
        # Keep closure presence so another build's integer candidate cannot
        # turn these unanalysed writes into an absence proof. Dependencies on
        # omitted names remain unrecognised, never promoted to trusted inputs.
        selected = {n for n in targets if n.startswith('__cpp_lib_') or n in integer_names}
        omitted = {n for n in writes if library_macro(n)} - selected
        targets = selected
    audited_names = targets | PURE_CANDIDATES
    candidates = set().union(*(g for _, _, g in parsed.values()))
    guards = {g for g in candidates if g not in predefines and g not in blocked
              and all(w['guard'] == g and w['value'] in ('', '1') for w in writes[g])
              and len({files[w['file']] for w in writes[g]}) == 1}
    by_name = {}
    for file in sorted(files, key=lambda f: (int(f.split('/', 1)[0]), f)):
        by_name.setdefault(file.split('/', 1)[1], []).append(file)

    def resolve(name, source=None, kind='include', quoted=False):
        if quoted and source and kind == 'include':
            local = str(Path(source).parent / name).replace('\\', '/')
            if local in files:
                return local
        name = str(Path(name)).replace('\\', '/')
        begin = int(source.split('/', 1)[0]) + 1 if source and kind == 'include_next' else 0
        return next((f for f in by_name.get(name, ()) if int(f.split('/', 1)[0]) >= begin), None)

    def clean(deps, conditions, guard_tests):
        # Exempt only the actual wrapper test, never arbitrary uses of its
        # name. The matching define precedes all includes in this block.
        remaining = list(conditions or [])
        removable = set()
        for guard in guard_tests:
            if guard in guards:
                remaining.remove('!defined(' + guard + ')')
                removable.add(guard)
        return set(deps) - {g for g in removable if not any(g in identifiers(c) for c in remaining)}

    guard_owners = {g: {w['file'] for w in writes[g]} for g in guards}
    include_evidence, edges, taints = [], {f: [] for f in files}, {f: set() for f in files}
    for file, (_, includes, _) in parsed.items():
        if file in unparsed:
            taints[file].add('<unparsed-file:' + file + '>')
        for kind, operand, deps, conditions, guard_tests in includes:
            match = re.fullmatch(r'(?:<([^>\n]+)>|"([^"\n]+)")', operand)
            target = resolve(match[1] or match[2], file, kind, bool(match[2])) if match else None
            include_evidence.append(dict(file=file, kind=kind, operand=operand,
                                         dependencies=sorted(deps), conditions=conditions, target=target))
            if not match:
                taints[file].update(deps | {'<computed-include>'})
            elif (match[1] or match[2]).startswith('/') or re.match(r'^[A-Za-z]:', match[1] or match[2]):
                taints[file].add('<absolute-include>')
            elif target:
                edges[file].append((target, clean(deps, conditions, guard_tests), conditions))
    entry_absences = DEFAULT_ABSENT_INPUTS - set(predefines) - set(blocked)
    compiler_inputs = ((set(predefines) | {'__cplusplus', '__STRICT_ANSI__'} | entry_absences) - set(blocked)
                       - {'__has_include', '__has_include_next'})
    # Undefined request alternatives are known false in a fresh TU only when
    # actual installed writes establish their role (a prefix is insufficient).
    request_roles = {n for n, ws in writes.items() if n.startswith('__glibcxx_want_')
                     and any(w['value'] in ('', None) for w in ws)} - set(predefines) - set(blocked)
    witnesses = None

    def plumbing(name):
        return (name in requests or name.startswith('__glibcxx_') and
                '__cpp_lib_' + name[10:] in writes)

    # These lexical proofs do not depend on the root. Avoid repeating them for
    # every write in every fresh TU (hundreds of thousands of calls on GCC 15).
    write_deps = {}
    for ws in file_writes.values():
        for w in ws:
            if w['name'] not in audited_names and not w['name'].startswith('__glibcxx_'):
                continue
            deps = clean(w['dependencies'], w['conditions'], w['guard_tests'])
            if w['name'].startswith('__glibcxx_'):
                feature = '__cpp_lib_' + w['name'][10:]
                if own_guard(feature, w['conditions']):
                    deps.discard(feature)
            write_deps[id(w)] = deps

    results = {}
    for root in sorted(by_name if roots is None else roots):
        start = resolve(root)
        if start is None:
            results[root] = dict(macros={}, taint=['<missing-root>'])
            continue
        reached, pending = set(), [start]
        while pending:
            file = pending.pop()
            if file not in reached:
                reached.add(file)
                pending.extend(t for t, _, _ in edges[file])
        inbound = {f: set() for f in reached}
        successors = {f: set() for f in reached}
        unknown = set().union(*(taints[f] for f in reached))
        cut_cache = {}
        def external_guards(deps, conditions, cut=None):
            result = set(deps)
            for guard in guards & result:
                if not conditions or not negative_only(guard, conditions):
                    continue
                if cut is None:
                    before = reached
                else:
                    # If no guard writer can be reached without this edge,
                    # its negative guard is true on first traversal in a fresh
                    # TU. A different earlier/sibling route defeats the proof.
                    if cut not in cut_cache:
                        before, pending = set(), [start]
                        while pending:
                            source = pending.pop()
                            if source not in before:
                                before.add(source)
                                pending.extend(t for t, _, _ in edges[source] if (source, t) != cut)
                        cut_cache[cut] = before
                    before = cut_cache[cut]
                if not (guard_owners[guard] & before):
                    result.remove(guard)
            return result

        root_edges = {f: [] for f in reached}
        for file in reached:
            for target, deps, conditions in edges[file]:
                cleaned = external_guards(deps, conditions, (file, target))
                root_edges[file].append((target, cleaned))
                inbound[target].update(cleaned)
                successors[file].add(target)
        propagate(inbound, successors)
        local = {}
        for file in sorted(reached):
            for w in file_writes[file]:
                local.setdefault(w['name'], []).append(w)
        reachable_writes = {n: list(ws) for n, ws in local.items()}
        # Prove resets separately in each writer file. In particular cfloat's
        # fallback must not invalidate float.h's covered initial reset.
        resets = []
        for name, ws in local.items():
            if name not in STANDARD_MACROS:
                continue
            removed = set()
            writer_files = {w['file'] for w in ws}
            for file in writer_files:
                own = [w for w in ws if w['file'] == file]
                removed.update(id(w) for w in own[:reset_prefix(own, require_coverage=len(writer_files) > 1)])
            if removed:
                local[name] = [w for w in ws if id(w) not in removed]
                resets.append(name)
        requests = {n for n in request_roles
                    if all(w['value'] in ('', None) for w in local.get(n, []))}
        compiler = compiler_inputs - local.keys()
        audited_local = {n: ws for n, ws in local.items()
                         if n in audited_names or n.startswith('__glibcxx_')}
        # An alias to an actual compiler predefine uses this capture's argv,
        # never a worker/default compiler value. Local writes and volatile or
        # overridden inputs have already been removed from `compiler`.
        compiler_values = {}
        if isinstance(predefines, dict):
            definitions = {}
            for n in compiler & predefines.keys():
                match = re.fullmatch(r'#define ' + re.escape(n) + r' (.*)', predefines[n])
                if match:
                    definitions[n] = match[1]
            for n in definitions:
                body, seen = n, set()
                while body in definitions and body not in seen:
                    seen.add(body)
                    body = definitions[body]
                if INTEGER.fullmatch(body):
                    compiler_values[n] = body

        def value_alias(name):
            return plumbing(name) or name in compiler_values

        @lru_cache(maxsize=None)
        def replacement_dependencies(body):
            # Also retain unsupported/volatile value chains as dependencies.
            # Reproduced snapshots may use build-dependent integers, but must
            # never hide a native input behind an unrecognised value alias.
            pending, seen = [body], set()
            while pending:
                name = pending.pop()
                if not name or not re.fullmatch(NAME, name) or name in seen:
                    continue
                seen.add(name)
                for w in local.get(name, []):
                    pending.append(w['value'])
                    # An unsupported helper can select its value through a
                    # native condition or a conditional include as well as a
                    # value alias. Preserve those dependencies for own snapshots.
                    deps = write_deps.get(id(w))
                    if deps is None:
                        deps = clean(w['dependencies'], w['conditions'], w['guard_tests'])
                    pending.extend(external_guards(deps, w['conditions']) | inbound[w['file']])
                if isinstance(predefines, dict) and name in predefines:
                    match = re.fullmatch(r'#define ' + re.escape(name) + r' (.*)', predefines[name])
                    if match:
                        pending.append(match[1])
            return frozenset(seen)

        # Materialize only inputs actually used by this root, rather than all
        # hundreds of unused compiler predefines in every SCC graph.
        dependency_edges = {}
        seeds = {n: set() for n in dependency_edges}
        value_sets = {n: {v} for n, v in compiler_values.items()}
        value_sets.update({n: set() for n in audited_local})
        value_users = {n: set() for n in value_sets}

        def direct(w):
            deps = external_guards(write_deps[id(w)], w['conditions'])
            # Own-ifndef plumbing never erases an include-path condition.
            return deps | inbound[w['file']]

        direct_deps = {id(w): direct(w) for ws in audited_local.values() for w in ws}
        condition_names = set()
        intrinsic, writers, invalid_names = {}, {}, set()
        for name, ws in audited_local.items():
            deps, own, bad = set(), set(), set()
            for w in ws:
                writers.setdefault(w['file'], set()).add(name)
                own.update(external_guards(write_deps[id(w)], w['conditions']))
                body = w['value']
                aliases = replacement_dependencies(body)
                deps.update(aliases)
                own.update(aliases)
                if body is not None and INTEGER.fullmatch(body):
                    value_sets[name].add(body)
                elif body in value_sets and value_alias(body):
                    value_users[body].add(name)
                if not (body is not None and INTEGER.fullmatch(body)):
                    if body and value_alias(body):
                        deps.add(body)
                        own.add(body)
                    elif not (name in requests and body in ('', None)):
                        bad.add(name)
                deps.update(direct_deps[id(w)])
            condition_names.update(deps)
            dependency_edges[name] = deps | unknown
            seeds[name] = bad
            intrinsic[name] = own
            if bad:
                invalid_names.add(name)
        for name in condition_names & (compiler | (requests - local.keys())):
            dependency_edges[name] = set()
            seeds[name] = set()
        propagate(value_sets, value_users)
        grounded = grounded_macros(start, root_edges, intrinsic, writers, invalid_names)
        expand = dependency_expander(dependency_edges, seeds, grounded)
        macros = {}
        for name, ws in sorted(audited_local.items()):
            if name not in targets:
                continue
            pairs, all_deps, all_bad = {}, set(unknown), set(unknown)
            for w in ws:
                deps = direct_deps[id(w)] | unknown
                body = w['value']
                deps.update(replacement_dependencies(body))
                vals = ({body} if body is not None and INTEGER.fullmatch(body)
                        else value_sets.get(body, set()) if value_alias(body or '') else set())
                if body and value_alias(body):
                    deps.add(body)
                bad = set().union(*(expand(d) for d in deps)) if deps else set()
                if not vals:
                    bad.add('<nonliteral-or-undef>')
                all_deps.update(deps)
                all_bad.update(bad)
                for value in vals:
                    entry = pairs.setdefault(value, [set(), set()])
                    entry[0].update(deps)
                    entry[1].update(bad)
            # Undef/unsupported writes can invalidate every literal pair.
            invalid = any(w['value'] is None or not (INTEGER.fullmatch(w['value']) or
                          value_alias(w['value']) and value_sets.get(w['value'])) for w in ws)
            if name in resets:
                # The reset proof licenses observed positive pairs, not an
                # absence/identity claim about a header that explicitly undefs.
                all_bad.add('<reset-undef>')
            macros[name] = dict(values=sorted(value_sets[name]), independent=not all_bad,
                                dependencies=sorted(all_deps), unrecognised=sorted(all_bad),
                                requirements=sorted(all_bad),
                                pairs={v: dict(independent=not (bad or invalid),
                                              dependencies=sorted(deps),
                                              requirements=sorted(bad | ({'<nonliteral-or-undef>'} if invalid else set())),
                                              unrecognised=sorted(bad | ({'<nonliteral-or-undef>'} if invalid else set())))
                                       for v, (deps, bad) in sorted(pairs.items())})
            # Form A witness: a positive literal pair may be independent on one
            # executable chain to its only writer file, whose writes read only
            # stable compiler inputs and settled support macros. Everything
            # else above (absence, identity, defaults, resets) keeps the union.
            for value, pair in macros[name]['pairs'].items():
                if not pair['requirements'] or unknown:
                    continue
                if witnesses is None:
                    witnesses = Witnesses(files, writes, guards, resolve, predefines, blocked,
                                          compiler_inputs, unparsed)
                found = witnesses.prove(start, reachable_writes[name], name, value)
                if found is not None and set(found['trusted']) < set(pair['requirements']):
                    pair['union_requirements'] = pair['requirements']
                    pair['requirements'], pair['unrecognised'] = list(found['trusted']), list(found['trusted'])
                    pair['independent'] = not found['trusted']
                    pair['witness'] = found
        results[root] = dict(macros=macros, taint=sorted(unknown), reset_prefixes=sorted(resets),
                            condition_macros={n: sorted(expand(n)) for n in sorted(condition_names & local.keys())
                                              if n in targets or n.startswith('__glibcxx_')})
        if integer_names is not None:
            results[root]['noninteger'] = sorted(omitted & local.keys())
    header_tests = {}
    for file, (ws, includes, _) in parsed.items():
        conditions = [c for w in ws for c in w['conditions']]
        conditions += [c for _, _, _, cs, _ in includes for c in cs or []]
        for c in conditions:
            for match in HEADER_TEST.finditer(c):
                predicate, operand = match.groups()
                key = header_test_key(predicate, operand, file)
                entry = header_tests.setdefault(key, dict(predicate=predicate, operand=operand, files=set()))
                entry['files'].add(file)
    header_tests = {k: dict(v, files=sorted(v['files'])) for k, v in sorted(header_tests.items())}
    result = dict(generator=VERSION, pure_candidates=sorted(PURE_CANDIDATES), roots=results,
                  # Evidence why no positive pair of this build has a witness.
                  **({'witness_disabled': witnesses.unbounded[:20]} if witnesses and witnesses.unbounded else {}),
                header_tests=header_tests,
                # Definitions and conditions live once in the full artifact.
                macros={n: ws for n, ws in sorted(writes.items()) if n in targets},
                support={n: ws for n, ws in sorted(writes.items()) if n in PURE_CANDIDATES or n.startswith('__glibcxx_')},
                guards=sorted(guards), includes=include_evidence, unparsed=unparsed,
                source_entry_absences=sorted(entry_absences),
                compiler_inputs={n: predefines.get(n) if isinstance(predefines, dict) else None
                                 for n in sorted(set(predefines) & compiler_inputs)},
                blocked_inputs=sorted(blocked))
    return apply_trust(result, trusted_inputs or {})
