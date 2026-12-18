#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""聚合 Clang -ftime-trace 产物，按知乎《C++ 项目编译优化》的方法定位瓶颈。

用法：
    make CXX=clang++ TRACE=1 clean && make CXX=clang++ TRACE=1
    make trace_report            # 默认读 build/pic/*.json
    python3 tools/trace_report.py <dir>

输出三张表：
  1. 各编译单元 ExecuteCompiler 总耗时降序（找最慢 TU）
  2. 按 name/detail 聚合的总耗时降序（找被反复处理的复杂头）
  3. 反向依赖：把「处理次数最多的头」映射回依赖它的 TU 数（读 .d）
"""
import sys, json, glob, os, collections


def load(path):
    try:
        with open(path) as f:
            return json.load(f)["traceEvents"]
    except Exception as e:
        print(f"skip {path}: {e}", file=sys.stderr)
        return []


def main(d="build/pic"):
    files = sorted(glob.glob(os.path.join(d, "*.json")))
    if not files:
        print(f"no -ftime-trace json in {d}/")
        print("hint: make CXX=clang++ TRACE=1 clean && make CXX=clang++ TRACE=1")
        return 0

    per_tu, agg, cnt = {}, collections.Counter(), collections.Counter()
    for p in files:
        ev = load(p)
        tu = os.path.basename(p)[:-5]
        ec = [e for e in ev if e.get("name") == "ExecuteCompiler" and "dur" in e]
        per_tu[tu] = max((e["dur"] for e in ec), default=0) / 1e6
        for e in ev:
            if e.get("ph") == "X" and "dur" in e:
                key = (e.get("name", ""), e.get("args", {}).get("detail", ""))
                agg[key] += e["dur"] / 1e6
                cnt[key] += 1
        # Frontend 的 Source 事件带文件名，用 args.detail 作头名
    print(f"=== 1. 编译单元耗时（{len(files)} 个 TU，秒）===")
    for tu, s in sorted(per_tu.items(), key=lambda x: -x[1])[:15]:
        print(f"  {s:8.2f}s  {tu}")
    print(f"  合计 {sum(per_tu.values()):.2f}s")

    print(f"\n=== 2. 按 name × detail 聚合（总耗时降序，知乎文核心指标）===")
    for (name, detail), s in agg.most_common(20):
        if s < 0.05:
            continue
        print(f"  {s:8.2f}s  ×{cnt[(name, detail)]:4d}  {name:18s} {detail[:90]}")

    print(f"\n=== 3. Source 类头文件的反向依赖（来自 -MMD 的 .d）===")
    dep = collections.Counter()
    for f in glob.glob(os.path.join(d, "*.d")):
        txt = open(f, errors="ignore").read().replace("\\\n", " ")
        if ":" not in txt:
            continue
        for x in set(txt.split(":", 1)[1].split()):
            if x.endswith((".h", ".hpp")):
                dep[os.path.normpath(x)] += 1
    for h, c in dep.most_common(15):
        size = os.path.getsize(h) / 1024 if os.path.exists(h) else 0
        head_s = agg[("Source", h)] + agg[("Source", os.path.basename(h))]
        print(f"  {c:3d} TU  {size:7.1f}K  trace_source={head_s:6.2f}s  {h}")
    print("\n提示：若某头的「TU 数 × 单次处理耗时」显著偏高，考虑前向声明 / 拆分该头；")
    print("      用 g++/clang++ -E 确认依赖是否真的被移除。")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "build/pic"))
