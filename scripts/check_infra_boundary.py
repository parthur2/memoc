#!/usr/bin/env python3
# scripts/check_infra_boundary.py —— 强制分层依赖：infra ← internal ← product
#
# 规则:
#   1. product/**.{h,cpp} 只允许 include infra/infra.h 和 infra/entity/*(纯数据层)
#   2. infra/**.{h,cpp} 不允许 include product 任何头(单向依赖)
#   3. infra 内部 Manager 之间不互相 include(走 Infra::instance().xxxManager())
#   4. product 只允许 include internal/internal.h 与 internal/entity/*(内部机制总入口)
#   5. internal/** 不允许 include product 任何头(内部机制独立于用户会话)
#   6. infra/** 不允许 include internal 任何头(infra 是最底层)
#
# 🔴 **include 路径两种形态都要判**（2026-11-04 加）：
#   ① 根相对形态："infra/llm/xxx.h"（include 根 = src/agent）—— 直接按前缀判。
#   ② 相对上跳形态："../../infra/llm/xxx.h"（相对**所在文件目录**）——
#      旧实现只判 ① ⇒ product 里写 "../../infra/llm/xxx.h" 能解析到
#      src/agent/infra/llm/xxx.h 却**不被捕获**（真实盲点）。
#      现在按「相对 root 解析后的真实路径」判 ⇒ 两种形态一视同仁。
#
# 用法:
#   python scripts/check_infra_boundary.py         # 默认检查 src/agent
#   python scripts/check_infra_boundary.py --src DIR
#
# 🔴 --src 指定的树必须与 agent **同构**（有 product/ infra/ internal/ 三层，
#    且 include 根就是那棵树的根）：本脚本按「include 相对 root 解析」判定，
#    根不匹配的树（如 src/storage）语义不适用，别拿它当结论。
import argparse
import os
import re
import sys

# infra 允许 product 直接 include 的白名单（子目录前缀 + 精确文件名）。
# entity/ = 纯数据层；infra.h = 总入口。其余 infra 内部子目录一律禁。
INFRA_ALLOWED_PREFIX = ('entity/',)
INFRA_ALLOWED_EXACT = ('infra.h',)
# internal 允许 product 直接 include 的白名单。
INTERNAL_ALLOWED_PREFIX = ('entity/',)
INTERNAL_ALLOWED_EXACT = ('internal.h',)

# 所有 #include "..." 的取用（只看带引号的本仓路径；<> 的系统头不管）。
INCLUDE_RE = re.compile(r'#include\s+"([^"]+)"')


def _iter_sources(root, subdir):
    """产出 (文件绝对路径, 相对 root 的目录, 文件内容)。"""
    full = os.path.join(root, subdir)
    if not os.path.isdir(full):
        return
    for dirpath, _, filenames in os.walk(full):
        for fn in sorted(filenames):
            if not fn.endswith(('.h', '.cpp', '.hpp', '.cc')):
                continue
            fpath = os.path.join(dirpath, fn)
            try:
                with open(fpath, 'r', encoding='utf-8', errors='replace') as f:
                    content = f.read()
            except OSError:
                continue
            yield fpath, os.path.relpath(dirpath, root).replace('\\', '/'), content


def _resolve(fdir_rel, inc):
    """把 include 解析成「相对 root 的目标路径」；根相对形态原样返回。"""
    inc = inc.replace('\\', '/')
    if inc.startswith('../'):
        return os.path.normpath(os.path.join(fdir_rel, inc)).replace('\\', '/')
    return inc


def _violation(fpath, inc, target, allowed_prefix, allowed_exact):
    """目标是否越过白名单；返回 (原始 include, 越界的子路径) 或 None。"""
    sub = target.split('/', 1)[1] if '/' in target else ''
    if sub.startswith(allowed_prefix) or sub in allowed_exact:
        return None
    return inc, sub


def check_product_to_infra(root):
    """规则 1：product 只能摸 infra/infra.h + infra/entity/*。"""
    out = []
    for fpath, fdir_rel, content in _iter_sources(root, 'product'):
        for m in INCLUDE_RE.finditer(content):
            inc, target = m.group(1), _resolve(fdir_rel, m.group(1))
            if not target.startswith('infra/'):
                continue
            bad = _violation(fpath, inc, target, INFRA_ALLOWED_PREFIX, INFRA_ALLOWED_EXACT)
            if bad:
                out.append((fpath, bad[0], bad[1]))
    return out


def check_product_to_internal(root):
    """规则 4：product 只能摸 internal/internal.h + internal/entity/*。"""
    out = []
    for fpath, fdir_rel, content in _iter_sources(root, 'product'):
        for m in INCLUDE_RE.finditer(content):
            inc, target = m.group(1), _resolve(fdir_rel, m.group(1))
            if not target.startswith('internal/'):
                continue
            bad = _violation(fpath, inc, target, INTERNAL_ALLOWED_PREFIX, INTERNAL_ALLOWED_EXACT)
            if bad:
                out.append((fpath, bad[0], bad[1]))
    return out


def check_no_product(root, subdir):
    """规则 2 / 5：infra、internal 都不许反向依赖 product。"""
    out = []
    for fpath, fdir_rel, content in _iter_sources(root, subdir):
        for m in INCLUDE_RE.finditer(content):
            inc, target = m.group(1), _resolve(fdir_rel, m.group(1))
            if target.startswith('product/'):
                out.append((fpath, inc, target[len('product/'):]))
    return out


def check_no_internal(root):
    """规则 6：infra 是最底层，不许依赖 internal。"""
    out = []
    for fpath, fdir_rel, content in _iter_sources(root, 'infra'):
        for m in INCLUDE_RE.finditer(content):
            inc, target = m.group(1), _resolve(fdir_rel, m.group(1))
            if target.startswith('internal/'):
                out.append((fpath, inc, target[len('internal/'):]))
    return out


def main():
    parser = argparse.ArgumentParser(description="infra/internal/product 边界检查")
    parser.add_argument('--src', default='src/agent', help='src 根目录')
    args = parser.parse_args()

    root = args.src
    if not os.path.isdir(root):
        print(f"ERROR: {root} not a directory", file=sys.stderr)
        sys.exit(2)

    groups = [
        ('product → infra', check_product_to_infra(root)),
        ('product → internal', check_product_to_internal(root)),
        ('infra → product', check_no_product(root, 'infra')),
        ('internal → product', check_no_product(root, 'internal')),
        ('infra → internal', check_no_internal(root)),
    ]
    total = sum(len(v) for _, v in groups)
    if total:
        print("=== [FAIL] infra/internal/product 边界检查 ===", file=sys.stderr)
        for label, items in groups:
            for fpath, inc, sub in items:
                print(f"  {fpath}", file=sys.stderr)
                print(f"    forbidden: #include \"{inc}\"", file=sys.stderr)
                print(f"    detail: '{sub}' 不在白名单 [{label}]", file=sys.stderr)
        print(f"\nTotal violations: {total}", file=sys.stderr)
        sys.exit(1)

    print("=== [PASS] infra/internal/product 边界检查 ===")
    for label, _ in groups:
        print(f"  {label}: 0 violations")
    sys.exit(0)


if __name__ == '__main__':
    main()
