#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read henge-profile kernel messages from stdin using the matching source tree."""
import re
import sys
from pathlib import Path


def report(header, counts, names):
    total, fallback = header['total'], header['fallback']
    if sum(header[k] for k in ('fused', 'neon', 'generated', 'fallback', 'exits')) != total:
        raise ValueError('execution path counts do not sum to total')
    if sum(counts.values()) != fallback:
        raise ValueError('incomplete fallback histogram')
    print(' '.join(f'{k}={v}' for k, v in header.items()))
    print(f'fallback/total {fallback / total:.2%}')
    for kind, count in sorted(counts.items(), key=lambda item: -item[1]):
        print(f'{names[kind]:20} {count:12} {count / fallback:7.2%} of fallback')


def main():
    source = Path(__file__).resolve().parents[1] / 'loader/ko-hosted/henge/blocks.h'
    body = source.read_text().split('enum op_kind {', 1)[1].split('};', 1)[0]
    names = re.findall(r'\bOP_[A-Z0-9_]+\b', re.sub(r'/\*.*?\*/', '', body, flags=re.S))
    pending = {}
    for line in sys.stdin:
        if 'henge-profile pid=' not in line:
            continue
        row = {k: int(v) for k, v in re.findall(r'([a-z]+)=(\d+)', line.split('henge-profile ')[1])}
        pid = row['pid']
        if 'total' in row:
            if pid in pending:
                report(*pending[pid], names)
            pending[pid] = (row, {})
        else:
            if pid not in pending or row['kind'] in pending[pid][1]:
                raise ValueError('missing header or duplicate kind')
            pending[pid][1][row['kind']] = row['count']
    if not pending:
        raise ValueError('no profile records')
    for header, counts in pending.values():
        report(header, counts, names)


if __name__ == '__main__':
    try:
        main()
    except (ValueError, KeyError, IndexError, ZeroDivisionError) as error:
        sys.exit(f'invalid Henge profile: {error}')
