#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Bambu Lab 面板配置/日志小工具（上位机原型）

当前版本面向 Linux；Windows 端后续把 --path 换成 MTP 挂载目录即可，
例如：

  python bambu_config.py --path "M:\\系统\\assets" show
  python bambu_config.py --path "M:\\系统\\assets" set wifi_ssid=Lab

设备上的对应目录：
  MTP -> 系统/assets
  系统内 -> /assets

配置文件：bambulab.txt
日志：bambulab.log
状态：bambulab_status.txt
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
from datetime import datetime

CONFIG_NAME = "bambulab.txt"
EXAMPLE_NAME = "bambulab.txt.example"
LOG_NAME = "bambulab.log"
STATUS_NAME = "bambulab_status.txt"

MASK_KEYS = {"wifi_password", "access_code", "cloud_token"}


def config_dir(path: str) -> str:
    if os.path.isdir(path):
        return path
    return os.path.dirname(os.path.abspath(path))


def config_path(path: str) -> str:
    d = config_dir(path)
    return os.path.join(d, CONFIG_NAME)


def parse_config(path: str) -> dict[str, str]:
    cfg: dict[str, str] = {}
    with open(path, "r", encoding="utf-8") as f:
        for lineno, raw in enumerate(f, 1):
            line = raw.strip()
            if not line or line.startswith("#") or line.startswith(";"):
                continue
            if "=" not in line:
                raise ValueError(f"第 {lineno} 行缺少等号：{line}")
            key, val = line.split("=", 1)
            key = key.strip()
            val = val.strip()
            if len(val) >= 2 and val[0] == val[-1] and val[0] in "\"'":
                val = val[1:-1]
            cfg[key] = val
    return cfg


def mask(key: str, value: str) -> str:
    if key not in MASK_KEYS or not value:
        return value
    if len(value) <= 4:
        return "*" * len(value)
    return value[:2] + "*" * (len(value) - 4) + value[-2:]


def cmd_template(args: argparse.Namespace) -> int:
    d = config_dir(args.path)
    os.makedirs(d, exist_ok=True)
    dst = os.path.join(d, CONFIG_NAME)
    if os.path.exists(dst) and not args.force:
        print(f"已存在：{dst}（加 --force 覆盖）")
        return 0
    example = os.path.join(d, EXAMPLE_NAME)
    if os.path.exists(example):
        shutil.copyfile(example, dst)
    else:
        # 兜底模板，尽量与设备端 example 保持一致
        with open(dst, "w", encoding="utf-8") as f:
            f.write(
                "# Bambu Lab 面板配置\n"
                "mode=lan\n"
                "wifi_ssid=\n"
                "wifi_password=\n"
                "printer_ip=\n"
                "printer_serial=\n"
                "access_code=\n"
                "printer_name=\n"
                "printer_model=P1S\n"
                "tls_verify=0\n"
                "language=zh\n"
                "log_level=info\n"
            )
    print(f"已生成：{dst}")
    return 0


def cmd_show(args: argparse.Namespace) -> int:
    path = config_path(args.path)
    if not os.path.exists(path):
        print(f"找不到 {path}", file=sys.stderr)
        return 1
    cfg = parse_config(path)
    for key in sorted(cfg):
        print(f"{key}={mask(key, cfg[key])}")
    return 0


def validate_cfg(cfg: dict[str, str]) -> list[str]:
    errs: list[str] = []
    mode = cfg.get("mode", "lan").lower()
    if mode not in {"lan", "mock", "cloud"}:
        errs.append(f"mode 未知：{mode}")
    if cfg.get("wifi_ssid") and not cfg.get("wifi_password"):
        errs.append("wifi_ssid 已填写，但 wifi_password 为空")
    if mode == "lan":
        for key in ("printer_ip", "printer_serial", "access_code"):
            if not cfg.get(key):
                errs.append(f"LAN 模式缺少 {key}")
        serial = cfg.get("printer_serial", "")
        code = cfg.get("access_code", "")
        if serial and len(serial) < 8:
            errs.append("printer_serial 太短（至少 8 位）")
        if code and len(code) != 8:
            errs.append(f"access_code 应为 8 位（当前 {len(code)} 位）")
    if mode == "cloud" and not cfg.get("cloud_token"):
        errs.append("cloud 模式需要 cloud_token（由上位机登录后写入）")
    return errs


def cmd_validate(args: argparse.Namespace) -> int:
    path = config_path(args.path)
    if not os.path.exists(path):
        print(f"找不到 {path}", file=sys.stderr)
        return 1
    cfg = parse_config(path)
    errs = validate_cfg(cfg)
    if errs:
        print("配置有问题：")
        for e in errs:
            print(f"  - {e}")
        return 1
    print(f"配置可用：{path}（mode={cfg.get('mode', 'lan')}）")
    return 0


def cmd_set(args: argparse.Namespace) -> int:
    path = config_path(args.path)
    if not os.path.exists(path):
        print(f"找不到 {path}，先执行 template", file=sys.stderr)
        return 1
    pairs = []
    for item in args.pairs:
        if "=" not in item:
            print(f"参数格式应为 key=value：{item}", file=sys.stderr)
            return 1
        k, v = item.split("=", 1)
        pairs.append((k.strip(), v.strip()))

    with open(path, "r", encoding="utf-8") as f:
        lines = f.readlines()
    seen = set()
    out = []
    for line in lines:
        stripped = line.strip()
        if stripped and not stripped.startswith(("#", ";")) and "=" in stripped:
            key = stripped.split("=", 1)[0].strip()
            for k, v in pairs:
                if key == k:
                    indent = line[: len(line) - len(line.lstrip())]
                    line = f"{indent}{k}={v}\n"
                    seen.add(k)
                    break
        out.append(line)
    for k, v in pairs:
        if k not in seen:
            out.append(f"{k}={v}\n")
    with open(path, "w", encoding="utf-8") as f:
        f.writelines(out)
    print(f"已更新 {path}：" + ", ".join(k for k, _ in pairs))
    return 0


def cmd_logs(args: argparse.Namespace) -> int:
    path = os.path.join(config_dir(args.path), LOG_NAME)
    if not os.path.exists(path):
        print(f"还没有日志：{path}")
        return 1
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        lines = f.readlines()
    for line in lines[-args.lines :]:
        print(line.rstrip())
    return 0


def cmd_status(args: argparse.Namespace) -> int:
    path = os.path.join(config_dir(args.path), STATUS_NAME)
    if not os.path.exists(path):
        print(f"还没有状态文件：{path}")
        return 1
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        print(f.read().rstrip())
    return 0


def main() -> int:
    p = argparse.ArgumentParser(
        description="Bambu Lab 面板配置/日志工具（设备目录：MTP 系统/assets）"
    )
    p.add_argument(
        "--path",
        default="/assets",
        help="设备 assets 目录，或 MTP 挂载目录（默认 /assets）",
    )
    sub = p.add_subparsers(dest="cmd", required=True)

    t = sub.add_parser("template", help="生成 bambulab.txt")
    t.add_argument("--force", action="store_true", help="覆盖已有配置")
    t.set_defaults(func=cmd_template)

    s = sub.add_parser("show", help="显示配置（敏感字段打码）")
    s.set_defaults(func=cmd_show)

    v = sub.add_parser("validate", help="检查配置")
    v.set_defaults(func=cmd_validate)

    st = sub.add_parser("set", help="修改配置，例如 set printer_ip=192.168.1.50")
    st.add_argument("pairs", nargs="+", metavar="key=value")
    st.set_defaults(func=cmd_set)

    l = sub.add_parser("logs", help="看最新日志")
    l.add_argument("-n", "--lines", type=int, default=40)
    l.set_defaults(func=cmd_logs)

    s2 = sub.add_parser("status", help="看设备写入的状态文件")
    s2.set_defaults(func=cmd_status)

    args = p.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
