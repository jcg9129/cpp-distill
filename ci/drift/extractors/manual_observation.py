# SPDX-License-Identifier: GPL-3.0-or-later
"""User observations have no fetchable baseline and cannot pass extraction."""
from evidence import EvidenceUnavailable


def extract(payload, metadata):
    # This is deliberately not a page parser. Never turn arbitrary HTTP 200
    # bytes, a display label alone, or a retained observation into a match.
    raise EvidenceUnavailable('User observation only; no reviewed official page baseline. Manual review required; no fetch attempted.')
