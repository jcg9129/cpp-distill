# SPDX-License-Identifier: GPL-3.0-or-later
"""Audited D3g rows; regenerate data/names/portable-traits.txt with this script."""
from pathlib import Path
import sys


def registry():
    rows = []
    def add(dialect, names, kind, clause, facts='strict'):
        for name in names.split():
            rows.append(f'{dialect} {name} {kind} [{clause}] {facts} verified')
    for version in (11, 14, 17, 20, 23):
        d = f'c++{version}'
        categories = ('is_void is_null_pointer is_integral is_floating_point is_array is_pointer '
                      'is_lvalue_reference is_rvalue_reference is_member_object_pointer '
                      'is_member_function_pointer is_enum is_union is_class is_function '
                      'is_reference is_member_pointer is_arithmetic is_fundamental is_object is_scalar is_compound '
                      'is_const is_volatile is_signed is_unsigned')
        if version == 11:
            categories = categories.replace('is_null_pointer ', '')
        if version >= 20:
            categories += ' is_bounded_array is_unbounded_array'
        for name in categories.split():
            clause = ('meta.unary.prop' if name in ('is_const', 'is_volatile', 'is_signed', 'is_unsigned')
                      else 'meta.unary.comp' if name in ('is_reference', 'is_member_pointer', 'is_arithmetic', 'is_fundamental', 'is_object', 'is_scalar', 'is_compound')
                      else 'meta.unary.cat')
            add(d, name, 'category', clause)
        add(d, 'vector', 'container', 'vector.overview')
        add(d, 'deque', 'container', 'deque.overview')
        add(d, 'array', 'container', 'array.overview')
        add(d, 'value_type', 'element', 'container.reqmts')
        add(d, 'is_same', 'identity', 'meta.rel')
        add(d, 'is_base_of', 'base', 'meta.rel')
        # System-use opacity alone does not certify a portable condition.
        add(d, 'enable_if conditional', 'opaque', 'meta.trans.other')
        if version >= 17:
            for names, kind, clause in ((categories, 'category', 'meta.unary.cat'),
                                        ('is_same', 'identity', 'meta.rel'),
                                        ('is_base_of', 'base', 'meta.rel')):
                for name in names.split():
                    if kind == 'category':
                        clause = ('meta.unary.prop' if name in ('is_const', 'is_volatile', 'is_signed', 'is_unsigned')
                                  else 'meta.unary.comp' if name in ('is_reference', 'is_member_pointer', 'is_arithmetic', 'is_fundamental', 'is_object', 'is_scalar', 'is_compound')
                                  else 'meta.unary.cat')
                    add(d, name + '_v', kind, clause)
        if version >= 14:
            add(d, 'enable_if_t', 'opaque', 'meta.trans.other')
            add(d, 'remove_reference_t', 'transform', 'meta.trans.ref')
            add(d, 'remove_cv_t', 'transform', 'meta.trans.cv')
            add(d, 'decay_t conditional_t', 'transform', 'meta.trans.other')
        if version >= 20:
            add(d, 'type_identity type_identity_t', 'opaque', 'meta.trans.other')
            add(d, 'span', 'container', 'views.span')
            add(d, 'ranges::range_value_t', 'element', 'range.prim')
            add(d, 'iter_value_t', 'element', 'iterator.assoc.types')
            add(d, 'remove_cvref_t', 'transform', 'meta.trans.other')
            add(d, 'same_as', 'identity', 'concept.same')
            add(d, 'derived_from', 'base', 'concept.derived')
            add(d, 'integral signed_integral unsigned_integral floating_point', 'category', 'concepts.arithmetic')
        add(d, 'numeric_limits::min numeric_limits::max numeric_limits::digits numeric_limits::is_signed',
            'integer-limit', 'numeric.limits.members', 'target-equal')
    return ('# SPDX-License-Identifier: GPL-3.0-or-later\n# version: portable-traits-1\n'
            '# dialect name classifier normative-clause facts verification\n'
            '# Audited against the named standard clauses; only verified rows certify.\n'
            '# Category atoms admit standard integers except char/wchar_t; identity needs target-equal.\n'
            + '\n'.join(sorted(rows)) + '\n')

if __name__ == '__main__':
    target = Path(__file__).resolve().parents[2] / 'data/names/portable-traits.txt'
    if '--check' in sys.argv:
        if target.read_text() != registry():
            sys.exit('portable trait registry needs regeneration')
    else:
        target.write_text(registry())
