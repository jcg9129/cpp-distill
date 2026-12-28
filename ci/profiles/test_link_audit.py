# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from link_audit import HEADER, audit, bind_name, check_reserved_demangling, conversion_operator, locate, reserved, run, symbols, tool

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).parent / 'fixtures'


class LinkAuditTests(unittest.TestCase):
    def test_nm_fixture_and_demangling(self):
        nm_output = (FIXTURES / 'link-audit-nm.txt').read_text()
        decoded = dict(line.split('|', 1) for line in
                       (FIXTURES / 'link-audit-demangled.txt').read_text().splitlines())
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            profile = root / 'judge.toml'
            profile.write_text('link = ["-static", "-lm", "-lpthread", "-lstdc++", "-lstdc++exp"]\n')
            library = root / 'libstdc++exp.a'
            library.write_bytes(b'fixture library bytes')
            invocations = []

            def run(argv, *, input=None):
                invocations.append(argv)
                if '-dM' in argv:
                    self.assertEqual(input, '')
                    return '#define __USER_LABEL_PREFIX__'
                if argv[1] == '-dumpmachine':
                    return 'fixture-triple'
                if argv[1].startswith('-print-file-name='):
                    self.assertEqual(argv[1], '-print-file-name=libstdc++exp.a')
                    return str(library)
                if argv[0].endswith('c++filt'):
                    self.assertIn(argv[1:], (['-n', '-p'], ['-n']))
                    # Every mangled fixture symbol is a function: its full
                    # demangling carries a parameter list that -p removes.
                    full = argv[1:] == ['-n']
                    return '\n'.join(decoded.get(raw, raw) + ('(...)' if full and raw in decoded else '')
                                     for raw in input.splitlines())
                self.assertEqual(argv[1:3], ['-A', '-P'])
                return nm_output

            with patch('link_audit.shutil.which', side_effect=lambda name: name), patch('link_audit.run', side_effect=run):
                output = audit(profile, root / 'g++')
                actual = output.read_bytes()
                self.assertEqual(audit(profile, root / 'g++').read_bytes(), actual)
            lines = actual.decode().splitlines()
            self.assertEqual(lines[:2], [HEADER, 'library|stdc++exp|libstdc++exp.a|sha256:' +
                                        hashlib.sha256(library.read_bytes()).hexdigest()])
            self.assertEqual(lines[2:], sorted([
                'bind|handle_contract_violation|_Z25handle_contract_violationRKNSt12experimental18contract_violationE',
                'bind|ns::f|_ZN2ns1fERKSt9exception', 'bind|operator new[]|_Znam',
                'bind|ns::hook|_ZN2ns4hookIiEEPFvvEv',
                'bind|operator delete|_ZdlPv', 'bind|malloc|malloc', 'bind|chdir|chdir',
                'bind|hook_variable|hook_variable', 'bind|common_variable|common_variable',
                'bind|small_common_variable|small_common_variable']))
            self.assertNotIn(b'\r', actual)
            self.assertTrue(actual.endswith(b'\n'))

    def test_reserved_entity_detection_uses_only_owning_scopes(self):
        for raw, decoded in [('_Z1fSt9exception', 'f(std::exception)'),
                             ('_ZN2ns1fEv', 'ns::f()'),
                             ('_ZN3foo3std1fEv', 'foo::std::f()'), ('_Znwm', 'operator new(unsigned long)')]:
            self.assertFalse(reserved(raw, decoded))
        self.assertFalse(reserved('_Zconversion', 'ns::C::operator ns::__types::X()'))
        self.assertTrue(reserved('_Zconversion', '__impl::C::operator ns::X()'))
        for prefix in ('typeinfo for ', 'typeinfo name for ', 'vtable for ', 'VTT for ',
                       'guard variable for ', 'construction vtable for '):
            self.assertTrue(reserved('_Zspecial', prefix + 'std::X'))
        self.assertEqual(bind_name('void ns::f<int>(int)'), 'ns::f')
        self.assertEqual(bind_name('ns::f[abi:cxx11]()'), 'ns::f')
        self.assertEqual(bind_name('std::vector<int> ns::f<double>(double)'), 'ns::f')
        self.assertEqual(bind_name('operator new[](unsigned long)'), 'operator new[]')
        self.assertEqual(bind_name('ns::C::operator()() const'), 'ns::C::operator()')
        self.assertEqual(bind_name('bool ns::operator< <int>(int, int)'), 'ns::operator<')
        self.assertTrue(conversion_operator('ns::C::operator std::vector<int>() const'))
        self.assertTrue(conversion_operator('ns::C::operator ::user::Key() const'))
        self.assertFalse(conversion_operator('operator new[]'))
        self.assertFalse(conversion_operator('operator delete[]'))

    def test_only_static_archives(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            library = root / 'libx.a'
            library.touch()
            with patch('link_audit.run', return_value=str(library)) as run:
                self.assertEqual(locate(root / 'g++', 'x', ['-m32', '-march=i686', '-mabi=sysv']), library)
                run.assert_called_once_with([root / 'g++', '-m32', '-march=i686', '-mabi=sysv', '-print-file-name=libx.a'])
            # Not found: the driver echoes the bare name. Shared objects and
            # import libraries are never tried.
            with patch('link_audit.run', return_value='libx.a'):
                with self.assertRaisesRegex(ValueError, 'only static archives'):
                    locate(root / 'g++', 'x', ['-m32', '-march=i686', '-mabi=sysv'])

    def test_data_binds_and_demangle_failures(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            profile = root / 'judge.toml'
            profile.write_text('link = ["-static", "-lexternal"]\n')
            library = root / 'libexternal.a'
            library.write_bytes(b'fixture archive')
            def tools(nm_line, minus_p, full):
                def run(argv, *, input=None):
                    if '-dM' in argv:
                        return '#define __USER_LABEL_PREFIX__'
                    if argv[1] == '-dumpmachine':
                        return 'fixture-triple'
                    if argv[0].endswith('c++filt'):
                        return minus_p if argv[1:] == ['-n', '-p'] else full
                    return str(library) + ': ' + nm_line
                return run
            common = (patch('link_audit.shutil.which', side_effect=lambda name: name),
                      patch('link_audit.locate', return_value=library))
            # A namespaced variable (or user vtable/typeinfo) cannot be rooted.
            for raw, plain in [('_ZN2ns3varE', 'ns::var'), ('_ZTVN2ns1CE', 'vtable for ns::C'),
                               ('_ZN2ns2fpE', 'void (*ns::fp)()')]:
                with self.subTest(raw=raw), common[0], common[1], \
                        patch('link_audit.run', side_effect=tools(raw + ' U', plain, plain)):
                    with self.assertRaisesRegex(ValueError, 'unsupported bind'):
                        audit(profile, root / 'g++')
            # A reserved data symbol is still dropped.
            with common[0], common[1], patch('link_audit.run', side_effect=tools(
                    '_ZNSt3var1xE U', 'std::var::x', 'std::var::x')):
                self.assertEqual(audit(profile, root / 'g++').read_text().splitlines()[2:], [])
            with common[0], common[1], patch('link_audit.run', side_effect=tools('_Zbad W 0 1', '_Zbad', '_Zbad')):
                with self.assertRaisesRegex(ValueError, 'cannot demangle'):
                    audit(profile, root / 'g++')

    def test_tool_order_and_bad_nm_output(self):
        cxx = Path('/toolchain/bin/g++')
        for successful, expected in [(0, '/toolchain/bin/triple-nm'), (1, '/toolchain/bin/nm'), (2, 'nm')]:
            seen = []
            def which(name):
                seen.append(name)
                return name if len(seen) == successful + 1 else None
            with patch('link_audit.shutil.which', side_effect=which):
                self.assertEqual(tool(cxx, 'triple', 'nm'), expected)
            self.assertEqual(len(seen), successful + 1)
        with self.assertRaisesRegex(ValueError, 'unrecognized nm'):
            symbols('not an nm record')

    def test_static_link_required(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            profile = Path(directory) / 'judge.toml'
            for link in ['["-lexternal"]', '["-static-libstdc++", "-lexternal"]', '[]']:
                profile.write_text('link = ' + link)
                with patch('link_audit.run') as invoke:
                    with self.assertRaisesRegex(ValueError, 'requires -static'):
                        audit(profile, 'g++')
                    invoke.assert_not_called()

    def test_multilib_flags_and_user_label_prefix(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            profile = root / 'judge.toml'
            profile.write_text('flags = ["-O2", "-m64", "-march=x86-64", "-mabi=sysv", "-std=c++23"]\n'
                               'link = ["-m32", "-static", "-lexternal", "-lother"]\n')
            library = root / 'libexternal.a'
            library.touch()
            expected = ['-m64', '-march=x86-64', '-mabi=sysv', '-m32']
            for prefix in ['#define __USER_LABEL_PREFIX__', '#define __USER_LABEL_PREFIX__ _',
                           '#define __USER_LABEL_PREFIX__ __', '']:
                calls = []
                def invoke(argv, *, input=None):
                    calls.append(argv)
                    if '-dM' in argv:
                        self.assertEqual(argv[1:], [*expected, '-dM', '-E', '-x', 'c++', '-'])
                        self.assertEqual(input, '')
                        return prefix
                    if argv[1] == '-dumpmachine':
                        return 'fixture-triple'
                    if str(argv[-1]).startswith('-print-file-name='):
                        self.assertEqual(argv[1:-1], expected)
                        self.assertIn(argv[-1], ['-print-file-name=libexternal.a', '-print-file-name=libother.a'])
                        return str(library)
                    return ''  # Empty nm inventory.
                with self.subTest(prefix=prefix), patch('link_audit.shutil.which', side_effect=lambda name: name), \
                        patch('link_audit.run', side_effect=invoke):
                    if prefix == '#define __USER_LABEL_PREFIX__':
                        audit(profile, root / 'g++')
                        self.assertEqual(len(calls), 6)
                    else:
                        with self.assertRaisesRegex(ValueError, '__USER_LABEL_PREFIX__'):
                            audit(profile, root / 'g++')
                        self.assertEqual(len(calls), 1)

    def test_reserved_demangling_tokenizer(self):
        allowed = [
            'std::hash<int>::operator()(int) const',
            'std::X<std::vector<unsigned long>, __types::Key>::f(std::exception const&)',
            'std::X<int>::~X()', 'std::operator<<(std::X<int>&, int)',
            'bool std::operator< <int>(int, int)',
            'bool std::operator<< <int>(int, int)',
            'std::X<int>::operator()() const', 'std::X::operator new[](unsigned long)',
            'std::X::operator bool() const',
            'std::f()::local_type::g()',
            'std::f()::{lambda(int, std::X<int>)#1}::operator()(int) const',
            'std::f()::{lambda(auto:1)#2}::operator()<int>(int) const',
            'std::(anonymous namespace)::f()',
            'std::f()::(anonymous namespace)::local_type',
            'std::X[abi:cxx11]::f(std::nullptr_t)',
            'std::X<(unsigned long)42ul, (std::mode)0>::f()',
            'void (*std::f<int>(int))(std::X<int>)',
            '__impl::f(__impl::X)',
        ]
        rejected = [
            'std::hash<Key>::operator()(Key const&) const',
            'std::hash<user::Key>::operator()(user::Key const&) const',
            'std::f(user::Key)', 'std::f(Key)', 'std::f(::Key)',
            'Key std::f()', 'user::Key std::f()',
            'std::filesystem::f(stat const&)',
            'std::X<std::vector<user::Key> >::f()',
            'std::X<ns::__impl::Key>::f()', 'ns::__impl::f()',
            'user::std::f()', 'stdish::Key',
            'std::f()::{lambda(Key)#1}::operator()(Key) const',
            'std::f()::local_type<Key>::g()',
            'std::(anonymous namespace)::f(Key)',
            '(anonymous namespace)::f()', '{lambda(int)#1}',
            'std::X::operator user::Key() const',
            'bool std::operator< <Key>(Key, Key)',
            'std::f()::{lambda(std::X<Key>)#1}::operator()() const',
            'std::X<int>::f(nullptr_t)',
            'std::X<int', 'std::f(int]', 'std::X[unknown:Key]',
        ]
        for decoded in allowed:
            with self.subTest(allowed=decoded):
                check_reserved_demangling(decoded)
        for decoded in rejected:
            with self.subTest(rejected=decoded):
                with self.assertRaisesRegex(ValueError, 'unsupported reserved symbol'):
                    check_reserved_demangling(decoded)
        for prefix in ('typeinfo for ', 'typeinfo name for ', 'vtable for ', 'VTT for ',
                       'guard variable for ', 'construction vtable for '):
            check_reserved_demangling(prefix + 'std::X<int>')
            with self.assertRaisesRegex(ValueError, 'possibly user specialization'):
                check_reserved_demangling(prefix + 'std::X<Key>')

    def test_common_data_specializations_and_conversions_fail_closed(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            profile = root / 'judge.toml'
            profile.write_text('link = ["-static", "-lexternal"]\n')
            library = root / 'libexternal.a'
            library.touch()
            cases = [
                ('_ZN2ns3varE', 'C', 'ns::var', 'ns::var', 'mangled data'),
                ('_Zstd', 'W', 'std::hash<Key>::operator()',
                 'std::hash<Key>::operator()(Key const&) const', 'user specialization'),
                ('_Zstdtemplate', 'U', 'void std::f<user::Key>', 'void std::f<user::Key>(user::Key)',
                 'user specialization'),
                ('_Zstdfunctype', 'U', 'std::function<void (Key)>::operator()',
                 'std::function<void (Key)>::operator()(Key) const', 'user specialization'),
                ('_Zconvert', 'U', 'ns::C::operator std::vector<int>',
                 'ns::C::operator std::vector<int>() const', 'conversion operator'),
                ('_Zconvertqualified', 'U', 'ns::C::operator ::user::Key',
                 'ns::C::operator ::user::Key() const', 'conversion operator'),
                ('_Zconvertbuiltin', 'W', 'ns::C::operator bool',
                 'ns::C::operator bool() const', 'conversion operator'),
            ]
            for raw, kind, decoded, full, reason in cases:
                def invoke(argv, *, input=None):
                    if '-dM' in argv:
                        return '#define __USER_LABEL_PREFIX__'
                    if argv[1] == '-dumpmachine':
                        return 'fixture-triple'
                    if argv[0].endswith('c++filt'):
                        return decoded if argv[1:] == ['-n', '-p'] else full
                    return f'{library}: {raw} {kind} 4 4'
                with self.subTest(raw=raw), patch('link_audit.shutil.which', side_effect=lambda name: name), \
                        patch('link_audit.locate', return_value=library), patch('link_audit.run', side_effect=invoke):
                    with self.assertRaisesRegex(ValueError, reason):
                        audit(profile, root / 'g++')
                    self.assertFalse(profile.with_name('judge-link.txt').exists())

    def test_reserved_non_templates_ignore_parameter_types(self):
        # A user cannot define a non-template std/__ function, so its
        # parameter types (e.g. POSIX `stat`) never make it a bind.
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            root = Path(directory)
            profile = root / 'judge.toml'
            profile.write_text('link = ["-static", "-lexternal"]\n')
            library = root / 'libexternal.a'
            library.touch()
            for raw, decoded, full in [
                    ('_Zstdarg', 'std::experimental::filesystem::equiv_files',
                     'std::experimental::filesystem::equiv_files(char const*, stat const&, char const*, stat const&)'),
                    ('_Zreserved', '__impl::f', '__impl::f(Key)')]:
                def invoke(argv, *, input=None):
                    if '-dM' in argv:
                        return '#define __USER_LABEL_PREFIX__'
                    if argv[1] == '-dumpmachine':
                        return 'fixture-triple'
                    if argv[0].endswith('c++filt'):
                        return decoded if argv[1:] == ['-n', '-p'] else full
                    return f'{library}: {raw} U'
                with self.subTest(raw=raw), patch('link_audit.shutil.which', side_effect=lambda name: name), \
                        patch('link_audit.locate', return_value=library), patch('link_audit.run', side_effect=invoke):
                    self.assertEqual(audit(profile, root / 'g++').read_text().splitlines()[2:], [])

    @unittest.skipUnless(shutil.which('g++-15'), 'local GCC 15 not installed')
    def test_real_gcc15_archive(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            profile = Path(directory) / 'local.toml'
            profile.write_text('link = ["-static", "-lstdc++exp"]\n')
            lines = audit(profile, 'g++-15').read_text().splitlines()
            self.assertEqual(lines[0], HEADER)
            self.assertRegex(lines[1], r'^library\|stdc\+\+exp\|libstdc\+\+exp\.a\|sha256:[0-9a-f]{64}$')
            self.assertTrue(any(line.startswith('bind|handle_contract_violation|_Z') for line in lines))
            self.assertEqual(lines[2:], sorted(set(lines[2:])))
            self.assertTrue(all(len(line.split('|')) == 3 for line in lines[2:]))
            compiler = Path(shutil.which('g++-15'))
            filt = tool(compiler, run([compiler, '-dumpmachine']), 'c++filt')
            self.assertEqual(bind_name(run([filt, '-n', '-p', '_ZN2ns4hookIiEEPFvvEv'])), 'ns::hook')
