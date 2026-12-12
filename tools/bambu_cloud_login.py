#!/usr/bin/env python3
"""Bambu cloud login helper for the B0.1 panel.

The panel itself only needs the printer's local media access code.  This host
tool logs in to the Bambu cloud with an email/phone + verification code, reads
the bound-device list, and writes a bambulab.txt with the media access code.
No password is stored or sent.
"""

import argparse
import json
import os
import stat
import sys
import urllib.error
import urllib.request

BASES = {
    "cn": "https://api.bambulab.cn",
    "global": "https://api.bambulab.com",
}
UA = "BambuStudio/01.10.01.50"
STATE_DIR = os.path.expanduser("~/.config/bambu_panel")
STATE_FILE = os.path.join(STATE_DIR, "cloud.json")  # 可被 --state 覆盖


def request(base, path, method="GET", body=None, token=None):
    data = None if body is None else json.dumps(body).encode()
    headers = {
        "Content-Type": "application/json",
        "Accept": "application/json",
        "User-Agent": UA,
        "X-BBL-Client-Type": "slicer",
        "X-BBL-Client-Version": "01.10.01.50",
    }
    if token:
        headers["Authorization"] = "Bearer " + token
    req = urllib.request.Request(base + path, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            raw = resp.read()
            return resp.status, json.loads(raw) if raw.strip() else {}
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            parsed = json.loads(raw) if raw.strip() else {}
        except Exception:
            parsed = {"raw": raw.decode("utf-8", "replace")[:500]}
        return e.code, parsed


def save_token(base, account, token, uid=None):
    os.makedirs(STATE_DIR, exist_ok=True)
    tmp = STATE_FILE + ".tmp"
    old = {}
    try:
        with open(STATE_FILE, encoding="utf-8") as f:
            old = json.load(f)
    except Exception:
        pass
    data = {"base": base, "account": account, "token": token}
    if uid:
        data["uid"] = str(uid)
    elif old.get("uid"):
        data["uid"] = old["uid"]
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f)
    os.chmod(tmp, stat.S_IRUSR | stat.S_IWUSR)
    os.replace(tmp, STATE_FILE)


def load_token():
    with open(STATE_FILE, encoding="utf-8") as f:
        return json.load(f)


def mask(code):
    return "****" + code[-2:] if code else "(none)"


def fetch_devices(base, token):
    status, reply = request(base, "/v1/iot-service/api/user/bind", token=token)
    if status != 200:
        raise SystemExit(f"device list failed: HTTP {status}: {reply}")
    devices = reply.get("devices") or []
    if not isinstance(devices, list):
        raise SystemExit("device list: unexpected response")
    return devices


def fetch_uid(base, token):
    status, reply = request(base, "/v1/design-user-service/my/preference", token=token)
    if status != 200:
        raise SystemExit(f"uid fetch failed: HTTP {status}: {reply}")
    uid = reply.get("uid")
    if isinstance(uid, bool) or uid is None:
        raise SystemExit("uid fetch: missing uid")
    if isinstance(uid, (int, float)):
        uid = str(int(uid))
    uid = str(uid)
    if not uid.isdigit():
        raise SystemExit("uid fetch: unexpected uid")
    return uid


def model_code(name):
    s = (name or "").upper().replace(" ", "").replace("-", "")
    if "A1MINI" in s:
        return "A1MINI"
    if "A1" in s:
        return "A1"
    if "P1S" in s:
        return "P1S"
    if "P1P" in s:
        return "P1P"
    if "X1" in s:
        return "X1C"
    return s or "A1"


def write_config(path, ip, device, code, base_config=None, cloud_uid="", cloud_token="",
                 cloud_only=False):
    lines = []
    if base_config and os.path.exists(base_config):
        with open(base_config, encoding="utf-8") as f:
            lines = [ln.rstrip("\n") for ln in f if not ln.startswith("#")]
    uid = cloud_uid
    token = cloud_token
    values = {
        "mode": "cloud" if cloud_only else "lan",
        "printer_serial": device.get("dev_id", ""),
        "printer_name": device.get("name") or "Bambu",
        "printer_model": model_code(device.get("dev_product_name") or device.get("dev_model_name")),
        "camera": "0" if cloud_only else "1",
        "tls_verify": "0",
    }
    if ip:
        values["printer_ip"] = ip
    if code:
        values["access_code"] = code
    if uid and token:
        values["cloud_account"] = "u_" + str(uid)
        values["cloud_token"] = token
        values["cloud_serial"] = device.get("dev_id", "")
    seen = set()
    out = []
    skip = {"printer_ip", "access_code"} if cloud_only else set()
    for ln in lines:
        key = ln.split("=", 1)[0].strip()
        if key in skip:
            continue
        if key in values:
            out.append(f"{key}={values[key]}")
            seen.add(key)
        else:
            out.append(ln)
    for key, value in values.items():
        if key not in seen:
            out.append(f"{key}={value}")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out) + "\n")
    os.chmod(path, stat.S_IRUSR | stat.S_IWUSR)


def main():
    global STATE_FILE
    ap = argparse.ArgumentParser()
    ap.add_argument("--region", choices=sorted(BASES), default="cn")
    ap.add_argument("--state", default=STATE_FILE,
                    help="profile JSON path; use a separate file per cloud account")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("send-code")
    p.add_argument("account", help="email or phone")

    p = sub.add_parser("login")
    p.add_argument("account")
    p.add_argument("code")

    sub.add_parser("devices")

    p = sub.add_parser("set-window")
    p.add_argument("--file", required=True, help="bambulab.txt to update")
    p.add_argument("--corner", choices=["tr", "tl", "br", "bl"], required=True)

    p = sub.add_parser("set-rotation")
    p.add_argument("--file", required=True, help="bambulab.txt to update")
    p.add_argument("--rotation", type=int, choices=[0, 90, 180, 270], required=True)

    p = sub.add_parser("apply")
    p.add_argument("--serial", required=True)
    p.add_argument("--ip", default="", help="LAN IP; omitted with --cloud-only")
    p.add_argument("--out", required=True, help="bambulab.txt to write")
    p.add_argument("--base-config", default=None, help="preserve Wi-Fi etc. from this file")
    p.add_argument("--cloud-only", action="store_true", help="write mode=cloud; no LAN fields")

    args = ap.parse_args()
    STATE_FILE = os.path.expanduser(args.state)
    base = BASES[args.region]

    if args.cmd == "send-code":
        field = "email" if "@" in args.account else "phone"
        status, reply = request(base, "/v1/user-service/user/sendemail/code"
                                if field == "email" else "/v1/user-service/user/sendsmscode",
                                method="POST",
                                body={field: args.account, "type": "codeLogin"})
        if status not in (200, 204):
            raise SystemExit(f"send code failed: HTTP {status}: {reply}")
        print(f"verification code sent to {args.account}")
        return

    if args.cmd == "login":
        status, reply = request(base, "/v1/user-service/user/login",
                                method="POST",
                                body={"account": args.account, "code": args.code})
        token = reply.get("accessToken") if isinstance(reply, dict) else None
        if status != 200 or not token:
            raise SystemExit(f"login failed: HTTP {status}: {reply}")
        uid = fetch_uid(base, token)
        save_token(base, args.account, token, uid)
        print(f"logged in; token saved to {STATE_FILE} (uid={uid})")
        return

    state = load_token()
    base = state.get("base", base)
    token = state.get("token")
    if not token:
        raise SystemExit("not logged in")
    if not state.get("uid"):
        uid = fetch_uid(base, token)
        save_token(base, state.get("account", ""), token, uid)
        state = load_token()

    devices = fetch_devices(base, token)
    if args.cmd == "set-window":
        path = os.path.expanduser(args.file)
        lines = []
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                lines = [ln.rstrip("\n") for ln in f if not ln.startswith("#")]
        out = []
        seen = False
        for ln in lines:
            if ln.split("=", 1)[0].strip() in ("window_corner", "window_pos"):
                out.append(f"window_corner={args.corner}")
                seen = True
            else:
                out.append(ln)
        if not seen:
            out.append(f"window_corner={args.corner}")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(out) + "\n")
        print(f"wrote window_corner={args.corner} to {path}")
        return

    if args.cmd == "set-rotation":
        path = os.path.expanduser(args.file)
        lines = []
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                lines = [ln.rstrip("\n") for ln in f if not ln.startswith("#")]
        out = []
        seen = False
        for ln in lines:
            if ln.split("=", 1)[0].strip() == "rotation":
                out.append(f"rotation={args.rotation}")
                seen = True
            else:
                out.append(ln)
        if not seen:
            out.append(f"rotation={args.rotation}")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(out) + "\n")
        print(f"wrote rotation={args.rotation} to {path}")
        return

    if args.cmd == "devices":
        for d in devices:
            print(f"{d.get('dev_id','?'):20s}  "
                  f"{(d.get('name') or '')[:24]:24s}  "
                  f"{(d.get('dev_product_name') or d.get('dev_model_name') or '')[:16]:16s}  "
                  f"online={d.get('online')}  code={mask(d.get('dev_access_code',''))}")
        return

    if args.cmd == "apply":
        match = next((d for d in devices if d.get("dev_id") == args.serial), None)
        if not match:
            raise SystemExit(f"serial {args.serial} not found in account")
        code = match.get("dev_access_code") or ""
        if not args.cloud_only and not args.ip:
            raise SystemExit("--ip is required unless --cloud-only")
        if not args.cloud_only and len(code) != 8:
            raise SystemExit("cloud did not return an 8-char media access code")
        write_config(args.out, args.ip, match, code, args.base_config,
                     state.get("uid", ""), token, args.cloud_only)
        print(f"wrote {args.out} for {args.serial} ({match.get('name') or ''}); "
              f"model={model_code(match.get('dev_product_name') or match.get('dev_model_name'))}")


if __name__ == "__main__":
    main()
