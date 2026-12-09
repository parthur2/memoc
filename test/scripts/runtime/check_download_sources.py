#!/usr/bin/env python3
# check_download_sources.py —— 「语言与版本」官方下载源可达性自检（联网）
# 作用：读 src/.memoc/runtime_catalog.yaml，对每门可安装语言的版本列表源与下载地址发 HEAD 请求，
#       确认配置里的地址真实可访问（改错域名 / 镜像下线 / 文件被删都会在这里报红）。
# 用法：
#   python test/scripts/runtime/check_download_sources.py
#   python test/scripts/runtime/check_download_sources.py --catalog <catalog.yaml> --timeout 30
# 退出码：0 = 全通过；1 = 有失败。
import argparse
import os
import sys
import urllib.error
import urllib.request

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

DEFAULT_CATALOG = os.path.join("src", ".memoc", "runtime_catalog.yaml")


def repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    for cand in [here, os.path.abspath(os.path.join(here, "..", "..", ".."))]:
        if os.path.isfile(os.path.join(cand, "src", ".memoc", "runtime_catalog.yaml")):
            return cand
    return os.path.abspath(os.path.join(here, "..", "..", ".."))


def parse_catalog(path):
    """极简解析：取 languages 下每门语言的 id / install_kind / versions_url / 种子地址。"""
    langs = {}
    current = None
    in_seed = False
    with open(path, "r", encoding="utf-8") as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            if not line.strip() or line.strip().startswith("#"):
                continue
            indent = len(line) - len(line.lstrip())
            stripped = line.strip()
            if indent == 2 and stripped.endswith(":"):
                current = stripped[:-1]
                langs[current] = {"id": current, "install_kind": "none", "versions_url": "", "seed_urls": []}
                in_seed = False
                continue
            if current is None:
                continue
            if indent == 4:
                in_seed = False
                if ":" in stripped:
                    key, val = stripped.split(":", 1)
                    val = val.strip().strip("'\"")
                    if key == "install_kind":
                        langs[current]["install_kind"] = val
                    elif key == "versions_url":
                        langs[current]["versions_url"] = val
                continue
            if indent >= 6 and stripped.startswith("url:"):
                in_seed = True
                val = stripped.split(":", 1)[1].strip().strip("'\"")
                if val:
                    langs[current]["seed_urls"].append(val)
    return langs


def head(url, timeout):
    """先 HEAD；服务端不支持 HEAD（405/416/501）时退回 GET（只读头部即断）。"""
    req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "memoc-runtime-check/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.headers.get("Content-Length", "")
    except urllib.error.HTTPError as exc:
        if exc.code not in (405, 416, 501):
            raise
    req = urllib.request.Request(url, method="GET", headers={"User-Agent": "memoc-runtime-check/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        resp.read(1)
        return resp.status, resp.headers.get("Content-Length", "")


def main():
    ap = argparse.ArgumentParser(description="检查 runtime catalog 里配置的官方下载源是否可达")
    ap.add_argument("--catalog", default=os.path.join(repo_root(), DEFAULT_CATALOG))
    ap.add_argument("--timeout", type=int, default=30)
    args = ap.parse_args()

    langs = parse_catalog(args.catalog)
    if not langs:
        print("[FAIL] 解析 catalog 失败：没读到任何语言")
        print("============")
        print("Total: 0/1")
        return 1

    passed = 0
    failed = 0
    for lang in langs.values():
        if lang["install_kind"] in ("", "none"):
            continue
        targets = []
        if lang["versions_url"]:
            targets.append(("版本列表源", lang["versions_url"]))
        for idx, url in enumerate(lang["seed_urls"][:1]):
            targets.append(("下载地址", url))
        if not targets:
            continue
        for label, url in targets:
            try:
                status, size = head(url, args.timeout)
                ok = status == 200
                detail = "HTTP %s" % status
                if size:
                    detail += " size=%s" % size
            except urllib.error.HTTPError as exc:
                ok = False
                detail = "HTTP %s" % exc.code
            except Exception as exc:  # noqa: BLE001 —— 任何网络异常都要报出来
                ok = False
                detail = str(exc)
            if ok:
                passed += 1
                print("[PASS] %s %s：%s（%s）" % (lang["id"], label, url, detail))
            else:
                failed += 1
                print("[FAIL] %s %s：%s（%s）" % (lang["id"], label, url, detail))

    print("============")
    total = passed + failed
    print("Total: %d/%d" % (passed, total))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
