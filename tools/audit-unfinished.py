#!/usr/bin/env python3
"""Validate the curated release inventory and render its Markdown report."""
import argparse
import collections
import json
from pathlib import Path, PurePosixPath
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
KINDS = {"partial": "已有但有限", "missing": "尚未提供",
         "verify": "待验证", "design": "设计边界"}
PRIORITIES = ("P0", "P1", "P2")


def inside(root, name):
    p = PurePosixPath(name)
    if p.is_absolute() or not p.parts or ".." in p.parts or "\\" in name:
        raise ValueError(f"非法路径 {name!r}")
    resolved = (root / name).resolve()
    if not resolved.is_relative_to(root.resolve()):
        raise ValueError(f"路径越界 {name!r}")
    return resolved


def validate(data, root):
    if not re.fullmatch(r"v\d+\.\d+\.\d+", data.get("version", "")):
        raise ValueError("版本格式错误")
    seen = set()
    for row in data["items"]:
        key = row["id"]
        if not re.fullmatch(r"[A-Z]+-\d{2}", key) or key in seen:
            raise ValueError(f"重复或非法编号 {key}")
        seen.add(key)
        if row["kind"] not in KINDS or row["priority"] not in PRIORITIES:
            raise ValueError(f"{key} 分类错误")
        if row["milestone"] != "按需" and not re.fullmatch(r"\d+\.\d+\.\d+", row["milestone"]):
            raise ValueError(f"{key} 版本计划错误")
        for field in ("area", "title", "action", "acceptance"):
            if not isinstance(row[field], str) or not row[field].strip():
                raise ValueError(f"{key} 缺少 {field}")
        if not row["evidence"]:
            raise ValueError(f"{key} 缺少证据")
        for evidence in row["evidence"]:
            path = inside(root, evidence["path"])
            if not path.is_file() or not evidence["text"] or evidence["text"] not in path.read_text(encoding="utf-8"):
                raise ValueError(f"{key} 证据不存在 {evidence['path']} {evidence['text']!r}")
    removed = set()
    for row in data["removed"]:
        path = inside(root, row["path"])
        if row["path"] in removed or path.exists() or not row["reason"]:
            raise ValueError(f"删除清单重复、仍存在或缺少原因 {row['path']}")
        removed.add(row["path"])


def cell(value):
    return str(value).replace("|", "\\|").replace("\n", " ")


def render(data, root):
    items = data["items"]
    kinds = collections.Counter(r["kind"] for r in items)
    priority = collections.Counter(r["priority"] for r in items if r["kind"] != "design")
    out = [
        f"# kilons {data['version']} 未完成事项审查与规划", "",
        "基于 v0.6.25 的 musl 移植源码更新。清单记录明确的实现边界和需复核的测试领域。"
        "这些条目不等同于已确认缺陷，数量也不能换算成 POSIX 完成率。"
        "证据链接指向源码或已有说明，验收项为后续工作目标。", "",
        "## 统计", "",
        f"共 {len(items)} 项，删除 {len(data['removed'])} 个废弃文件。", "",
        "| 分类 | 数量 |", "| --- | ---: |",
    ]
    for kind, label in KINDS.items():
        out.append(f"| {label} | {kinds[kind]} |")
    out += ["", "排除设计边界后的优先级分布", "", "| 优先级 | 数量 | 含义 |",
            "| --- | ---: | --- |"]
    for key, label in zip(PRIORITIES, ("优先验证启动、数据和长时间运行",
                                      "主要功能扩展或平台接入", "按使用需求扩展")):
        out.append(f"| {key} | {priority[key]} | {label} |")
    out += ["", "## 版本顺序", "",
            "| 计划版本 | 范围 |", "| --- | --- |",
            "| 0.6.25 | musl 静态运行库与 kilons 原生 ABI 适配 |",
            "| 0.6.26 | 多接口网络、DNS、IPv6 及客机互操作 |",
            "| 0.6.27 | 虚拟内存与用户进程多核调度 |",
            "| 0.6.28 | 动态链接、C++、locale、POSIX 与 Shell |",
            "| 0.6.29 | 目标 Qt、KDE、Xwayland 和图形接口 |",
            "| 0.6.30 | 按需求扩展设备、图形与工具 |", "",
            "版本号为建议排期，跨模块依赖与验收结果会影响交付顺序。", "",
            "## 逐项清单", ""]
    milestones = sorted({r["milestone"] for r in items if r["milestone"] != "按需"}) + ["按需"]
    for version in milestones:
        selected = [r for r in items if r["milestone"] == version]
        if not selected:
            continue
        out += [f"### {version}", "",
                "| 编号与事项 | 状态 / 优先级 | 证据 | 后续工作 | 验收 |",
                "| --- | --- | --- | --- | --- |"]
        for row in selected:
            refs = []
            for e in row["evidence"]:
                contents = (root / e["path"]).read_text(encoding="utf-8")
                line = contents[:contents.index(e["text"])].count("\n") + 1
                refs.append(f"[{e['path']}]({Path('..') / e['path']}#L{line})")
            values = [row["id"] + " · " + row["area"] + " · " + row["title"],
                      KINDS[row["kind"]] + " / " + row["priority"],
                      "、".join(refs), row["action"], row["acceptance"]]
            out.append("| " + " | ".join(map(cell, values)) + " |")
        out.append("")
    out += ["## 已删除的废弃文件", "", "| 文件 | 原因 |", "| --- | --- |"]
    for r in data["removed"]:
        out.append(f"| {cell(r['path'])} | {cell(r['reason'])} |")
    out += ["", "## 复查", "", "在源码根目录执行", "", "```bash",
            "python3 tools/audit-unfinished.py --check", "make -j4 check-core",
            "make check-network-sanitize", "make check-install", "```", "",
            "具备 QEMU 和 xorriso 时执行客机测试", "", "```bash",
            "make check-core-guest", "make check-install-guest", "make check-storage-guest",
            "make check-ipv6-guest", "```", "",
            "客机结果需在实际运行后记录。设计边界不计入待开发优先级。"
            "本表为人工审查条目，新增实现后应同时更新 JSON、生成报告并补充测试。", ""]
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--write", action="store_true", help="重新生成 Markdown")
    group.add_argument("--check", action="store_true", help="检查 Markdown 与清单一致")
    args = parser.parse_args()
    manifest = ROOT / "audit/unfinished-v0.6.25.json"
    report = ROOT / "audit/UNFINISHED-v0.6.25.md"
    try:
        data = json.loads(manifest.read_text(encoding="utf-8"))
        validate(data, ROOT)
        rendered = render(data, ROOT)
        if args.write:
            report.write_text(rendered, encoding="utf-8")
        elif args.check and (not report.is_file() or report.read_text(encoding="utf-8") != rendered):
            raise ValueError("报告过期，请运行 python3 tools/audit-unfinished.py --write")
    except (OSError, ValueError, KeyError, TypeError) as e:
        print(f"审查失败 {e}", file=sys.stderr)
        return 1
    print(f"审查通过 {len(data['items'])} 项，删除 {len(data['removed'])} 个文件")
    return 0


if __name__ == "__main__":
    sys.exit(main())
