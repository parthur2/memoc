#!/usr/bin/env python3
"""check_infra_boundary_selftest.py —— 边界闸门自身的回归测试（check_infra_boundary.py 能不能抓到该抓的）。

为什么要有这个：闸门最大的风险不是「报红」，是**恒绿** ——
include 形态漏了一种 ⇒ 那种形态里的越层永远抓不到 ⇒ 闸门看着在跑，实际是空的。
而且这个闸门此前**从未被任何入口调用过**（configure 没调、一键链没调）⇒ 恒绿风险更实。

本脚本造一批最小 src/agent 树（product/infra/internal 三层），逐条断言：
  ① 合法形态（infra/infra.h、infra/entity/*、internal/internal.h、internal/entity/*、
     同层相对 include、指向 utils 的相对 include）⇒ 必须**不报**；
  ② 越层形态（product→infra 内部头、product→internal 内部头、infra→product、
     internal→product、infra→internal）⇒ 必须**报红**；
  ③ 同一份越层用**相对上跳**写法（"../../infra/llm/x.h"）⇒ 也必须报红
     （旧实现只看根相对形态，这是真实盲点）。

跑法：python test/scripts/check_infra_boundary_selftest.py
退出码：0 = 全过；1 = 有形态漏报。
"""
import os
import shutil
import subprocess
import sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPT = os.path.join(ROOT, "scripts", "check_infra_boundary.py")
TMP = os.path.join(ROOT, "tmp", "_infra_boundary_selftest")

# 每项：(形态名, [(相对路径, 文件内容)], 期望违规数)
# 期望违规数 = 0  ⇒ 合法的，必须放行；> 0 ⇒ 越层的，必须报红（且条数要对）。
CASES = [
    ("product 摸 infra 总入口（合法）",
     [("product/round/round.cpp", '#include "infra/infra.h"\n')], 0),
    ("product 摸 infra 纯数据层（合法）",
     [("product/round/round.cpp", '#include "infra/entity/message.h"\n')], 0),
    ("product 摸 internal 总入口（合法）",
     [("product/round/round.cpp", '#include "internal/internal.h"\n')], 0),
    ("product 摸 internal 纯数据层（合法）",
     [("product/round/round.cpp", '#include "internal/entity/x.h"\n')], 0),
    ("product 摸同层（合法）",
     [("product/round/round.cpp", '#include "product/agent.h"\n')], 0),
    ("product 相对上跳摸 utils（合法，utils 不归本规则管）",
     [("product/round/round.cpp", '#include "../../../utils/support/json_mini.h"\n')], 0),
    ("product 摸 infra 内部头（越层）",
     [("product/round/round.cpp", '#include "infra/llm/llm_error_policy.h"\n')], 1),
    ("product 相对上跳摸 infra 内部头（越层 · 旧实现的盲点）",
     [("product/round/round.cpp", '#include "../../infra/llm/x.h"\n')], 1),
    ("product 摸 internal 内部头（越层）",
     [("product/round/round.cpp", '#include "internal/compress/compress_run.h"\n')], 1),
    ("infra 反向依赖 product（越层）",
     [("infra/infra.cpp", '#include "product/agent.h"\n')], 1),
    ("internal 反向依赖 product（越层）",
     [("internal/internal_task.cpp", '#include "product/agent.h"\n')], 1),
    ("infra 依赖 internal（越层）",
     [("infra/infra.cpp", '#include "internal/internal.h"\n')], 1),
]


def build_case(files):
    """造一棵最小 src/agent 树，返回树根。"""
    base = os.path.join(TMP, "case")
    if os.path.isdir(base):
        shutil.rmtree(base, ignore_errors=True)
    for rel, content in files:
        p = os.path.join(base, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(content)
    return base


def run_case(base):
    """跑闸门，返回 (退出码, 输出)。"""
    p = subprocess.run([sys.executable, SCRIPT, "--src", base],
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    return p.returncode, (p.stdout or "") + (p.stderr or "")


def main():
    if os.path.isdir(TMP):
        shutil.rmtree(TMP, ignore_errors=True)
    os.makedirs(TMP, exist_ok=True)
    fails = []
    try:
        for name, files, expect in CASES:
            base = build_case(files)
            rc, out = run_case(base)
            if expect == 0:
                ok = (rc == 0)
                detail = "期望 0 违规，实际退出码 %d" % rc
            else:
                ok = (rc == 1)
                detail = "期望报红（退出码 1），实际退出码 %d" % rc
            if ok and expect > 0:
                # 还要核对报出来的条数对不对（别一次报一堆掩盖了漏报）
                want = "Total violations: %d" % expect
                if want not in out:
                    ok = False
                    detail = "条数不对：期望「%s」" % want
            print("[%s] %s%s" % ("PASS" if ok else "FAIL", name,
                                 "" if ok else "  ← " + detail))
            if not ok:
                fails.append(name)
                print("      输出：%s" % out.replace("\n", " | ").strip()[:400])
    finally:
        shutil.rmtree(TMP, ignore_errors=True)

    print("=" * 60)
    if fails:
        print("selftest 失败 %d 项：%s" % (len(fails), "、".join(fails)))
        return 1
    print("== 边界闸门自测：PASS（%d 项形态全过，防恒绿）==" % len(CASES))
    return 0


if __name__ == '__main__':
    sys.exit(main())
