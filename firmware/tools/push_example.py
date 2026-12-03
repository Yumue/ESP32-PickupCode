#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""向 ESP32 取件码屏推送一条取件码。

示例：
    python tools/push_example.py --host 192.168.1.50 --code 8-2-3028 ^
        --station 菜鸟驿站 --phone 1234 --token pickup123

只使用 Python 标准库，不需要安装 requests。
"""

import argparse
import urllib.error
import urllib.parse
import urllib.request


def main() -> None:
    parser = argparse.ArgumentParser(description="向 ESP32 取件码屏推送一条取件码")
    parser.add_argument("--host", required=True, help="ESP32 的 IP，例如 192.168.1.50")
    parser.add_argument("--code", required=True, help="取件码，例如 8-2-3028")
    parser.add_argument("--station", default="", help="驿站/柜机名称，可选")
    parser.add_argument("--phone", default="", help="手机号后四位，可选")
    parser.add_argument("--token", required=True, help="config.h 里的 PUSH_TOKEN")
    parser.add_argument("--port", type=int, default=80, help="HTTP 端口，默认 80")
    args = parser.parse_args()

    data = urllib.parse.urlencode({
        "code": args.code,
        "station": args.station,
        "phone": args.phone,
        "token": args.token,
    }).encode("utf-8")

    url = f"http://{args.host}:{args.port}/api/push"
    request = urllib.request.Request(
        url,
        data=data,
        method="POST",
        headers={"Content-Type": "application/x-www-form-urlencoded;charset=UTF-8"},
    )

    try:
        with urllib.request.urlopen(request, timeout=10) as response:
            body = response.read().decode("utf-8", errors="replace")
            print(f"HTTP {response.status}: {body}")
    except urllib.error.HTTPError as error:
        body = error.read().decode("utf-8", errors="replace")
        raise SystemExit(f"推送失败 HTTP {error.code}: {body}")
    except urllib.error.URLError as error:
        raise SystemExit(f"连接失败: {error.reason}")


if __name__ == "__main__":
    main()
