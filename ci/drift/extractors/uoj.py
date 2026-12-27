# SPDX-License-Identifier: GPL-3.0-or-later
"""UOJ's published FAQ environment, not custom-test discovery output."""
from ._support import command, html, match, one, record


def extract(payload, metadata):
    root = html(payload, metadata)
    article = one(root.all('article'), 'FAQ article')
    environment = one((s for s in article.all('section')
                       if any('UOJ的测评环境' in h.text() for h in s.all('h4'))),
                      'environment section')
    runtime = one((p.text() for p in environment.all('p')
                   if p.text().startswith('测评环境是 ')), 'OS paragraph')
    cpp = one((p for p in environment.all('p') if p.text().startswith('C++的编译器是 ')),
              'C++ paragraph')
    # Watch the dialect-selection rule as well as the base command. A changed
    # version/command/OS is drift; a missing/ambiguous rule is a parser failure.
    version = match(r'C\+\+的编译器是 g\+\+ ([\d.]+)，编译命令：.*', cpp.text(), 'GCC version')[1]
    codes = list(cpp.all('code'))
    base, standard = (one(codes[:1], 'base command'), one(codes[1:], 'standard flag'))
    match(r'。如果选择 C\+\+11 会在编译命令后面添加\s*-std=c\+\+11\s*（C\+\+14 / C\+\+17 / C\+\+20 同理）。',
          cpp.text().split(base.text(), 1)[1], 'C++20 selection rule')
    match(r'-std=c\+\+11', standard.text(), 'standard flag')
    return record('C++ 20', version, command(base.raw()) + ['-std=c++20'],
                  [runtime], label='C++ 20')
