#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run checks afresh and publish their output, including failures and skips."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
SUITES = [
    ('check', '模型、输入输出、并发与故障恢复', 'PASS health:'),
    ('check-release', 'Hosted v0.3.0 差分', 'PASS Hosted reference:'),
    ('check-core', '独立核心编译与外部符号', 'vtee-core.'),
    ('check-qmp', 'QEMU TCG 生命周期', 'PASS QMP lifecycle'),
]
LIMITS = ['EL1 强制隔离与异常路由', '内核模块执行和真实 KVM 启动',
          '客体多核并行和硬件中断', '性能相对原生 KVM 的比例']


def run(target, label, marker, args):
    row = dict(target=target, label=label)
    if target == 'check-qmp' and args.skip_qmp:
        return dict(row, status='skipped', log='--skip-qmp')
    cmd = ['make', '--no-print-directory', 'CC=' + args.cc, 'CFLAGS=' + args.cflags, target]
    try:
        p = subprocess.run(cmd, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, timeout=180)
    except (OSError, subprocess.TimeoutExpired) as exc:
        return dict(row, status='failed', log=str(exc))
    passed = p.returncode == 0 and marker in p.stdout
    return dict(row, status='passed' if passed else 'failed', log=p.stdout, code=p.returncode)


def write(path, text):
    with tempfile.NamedTemporaryFile(mode='w', dir=path.parent, delete=False, encoding='utf-8') as f:
        f.write(text)
    os.replace(f.name, path)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--skip-qmp', action='store_true')
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--cflags', default='-O2 -fsanitize=undefined -fsanitize-trap=all')
    parser.add_argument('--out', type=Path, default=ROOT / '.build' / 'report')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    stamp = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')
    data = dict(started_utc=stamp, machine=platform.machine(), host_release=os.uname().release,
                compiler=args.cc, cflags=args.cflags, untested=LIMITS, schema=1)
    sources = [p for p in ROOT.iterdir() if p.suffix in ('.c', '.h', '.py', '.sha256')
               or p.name == 'Makefile']
    data['sha256'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(sources)}
    rows = [run(*s, args) for s in SUITES]
    data['suites'] = rows
    m = re.search(r'^MODEL (.+)$', rows[0]['log'], re.M)
    if m and rows[0]['status'] == 'passed':
        data['model'] = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', m[1])}
    elif rows[0]['status'] == 'passed':
        rows[0]['status'] = 'failed'
    labels = {'passed': '通过', 'skipped': '未运行', 'failed': '失败'}
    states = {r['status'] for r in rows}
    status = 'failed' if 'failed' in states else 'skipped' if 'skipped' in states else 'passed'
    data['status'] = 'partial' if status == 'skipped' else status
    labels['partial'] = '部分完成'
    lines = ['# vTEE 软件模型验收报告', '', f"本轮检查{labels[data['status']]}。时间 {stamp}。",
             f"运行环境 {data['machine']} / {data['host_release']}。测试编译参数 `{args.cc} {args.cflags}`。核心尺寸检查单独使用 `-O2 -ffreestanding`。",
             '', '| 检查 | 结果 |', '|---|---|']
    lines.extend(f"| {r['label']} | {labels[r['status']]} |" for r in rows)
    if 'model' in data:
        model = data['model']
        lines.extend(['', '## 默认配置快照', '',
                      f"版本 {model['version']}，每组最多 {model['max_cpus']} 个逻辑端点，"
                      f"组结构占 {model['group_bytes']} 字节。",
                      f"设备位图 `{model['devices']:#x}`，模型操作位图 `{model['cpu_caps']:#x}`。"
                      "位定义见 vtee.h。仅代表默认实例，不能推断硬件特性。"])
    lines.extend(['', '## 本轮未覆盖', ''] + ['- ' + x for x in LIMITS])
    lines.extend(['', '## 本轮输出'])
    for r in rows:
        lines.extend(['', '### ' + r['target'], '', '```text', r['log'].rstrip(), '```'])
    write(args.out / 'acceptance.json', json.dumps(data, ensure_ascii=False, indent=2) + '\n')
    write(args.out / 'acceptance.md', '\n'.join(lines) + '\n')
    for r in rows:
        print(r['target'], r['status'])
    print(args.out)
    return int(status == 'failed')


if __name__ == '__main__':
    raise SystemExit(main())
