# ESP32 取件码屏

用 ESP32-WROOM + 4.2 寸三色墨水屏做一个常亮的取件码看板：

- **网页手动录入**：手机/电脑打开 ESP32 的网页，输入取件码、驿站、手机后四位。
- **mDNS 域名访问**：不用记 IP，同一局域网直接打开 `http://pickup.local/`；mDNS 不可用时再用串口打印的 IP。
- **HTTP 推送入口**：保留 `/api/push`，后面接短信转发器、Android 通知转发或脚本时不用改固件。
- **本地保存**：取件码存在 ESP32 的 NVS 里，断电不丢；不上传公网。
- **墨水屏显示**：最多显示最新 3 条待取，正文 16px 原生点阵字，取件码 32px；最新一条左侧红标 + 红底白字“最新”；标题旁有猫脸，空状态是猫爪 +“喵 暂无取件码”。
- **不显示实时分钟**：顶部只显示日期 + 星期，不再每分钟刷新时钟；屏幕只在启动、数据变化、Wi-Fi/NTP 状态变化时刷新。
- **不做逆向**：不抓包、不绕过菜鸟/驿站鉴权，只接收你自己录入或转发的数据。

> 当前是 MVP：网页录入 + 推送接口 + 屏幕显示。短信自动解析还没接，推送端可以先用手动 `curl` 或后面的转发器。

## 硬件

| 项目 | 配置 |
| --- | --- |
| 主控 | ESP32-WROOM（ESP32-D0WD-V3） |
| 屏幕 | 4.2 寸三色 UC8176，`GxEPD2_420c_WFT0420CZ15`，400×300 |
| 接线 | SCK=GPIO18，SDA/DIN=GPIO23，CS=GPIO5，DC=GPIO17，RST=GPIO16，BUSY=GPIO19，PWR 不接 |
| 串口 | 按实际端口改，例如 `COM8`；`COM3`/`COM4` 可能是蓝牙虚拟串口 |

三色屏整屏刷新约 16.5 秒。当前固件按整刷方案运行，不做实用局部刷新。

### 刷新策略

- 当前：所有变化都走三色整刷，保留红色；单次约 16.5 秒。
- 原因：这块三色 UC8176 的红色颜料没有局部刷新波形，窗口命令实测不能只驱动局部区域。
- 启动：先等 Wi-Fi/NTP，最多 8 秒再首刷，避免先刷“未连接”再刷第二次。
- 驱动里保留了黑白窗口局刷代码，但只建议在换用同尺寸黑白 UC8176 面板后再启用。

## 快速开始

### 1. 配置 Wi-Fi

```powershell
Copy-Item firmware\main\secrets.example.h firmware\main\secrets.h
```

编辑 `firmware/main/secrets.h`：

```c
#define WIFI_SSID       "你的Wi-Fi"
#define WIFI_PASSWORD   "你的密码"
```

`secrets.h` 已被 `.gitignore` 忽略，不要提交。

### 2. 编译

ESP-IDF 6.0.3：

```powershell
$env:IDF_TOOLS_PATH='C:\Espressif'
& 'D:\esp\v6.0.3\esp-idf\export.ps1'
cd D:\ESP32\PickupCode\firmware
idf.py build
```

首次构建会自动从组件仓库下载 `espressif/mdns`（当前锁定 1.15.1）；`managed_components/` 和 `build/` 不需要提交。

### 3. 烧录

先按住开发板 **BOOT** 键进入下载模式，再执行：

```powershell
idf.py -p COM8 flash monitor
```

> 烧录前确认 BOOT 已按住；如果连不上，松开 BOOT 再按一下 EN/RESET，然后重试。

### 4. 打开网页

串口日志会打印：

```text
Wi-Fi OK，IP: 192.168.x.x
网页已启动: http://<ESP32-IP>/
mDNS OK: http://pickup.local/
```

优先用浏览器打开：

```text
http://pickup.local/
```

`pickup.local` 由 ESP32 的 mDNS 广播。Android、iOS、macOS、大多数 Linux 默认支持；Windows 如果解析不了，安装 Bonjour 或退回到串口日志里的 IP。墨水屏顶部优先显示 `pickup.local`，mDNS 没起来时显示 IP。

## 网页功能

- 添加：取件码必填，驿站/柜机、手机后四位可选。
- 待取列表：最新一条红色侧标 + 红底白字“最新”；可“标记已取”或“删除”。
- 已取列表：可恢复为待取，或清空已取。
- 添加/删除后会自动通知墨水屏刷新；网页每 5 秒拉一次列表。

网页手动录入**不需要 token**，但只建议在家庭/实验室局域网使用；不要做公网端口映射。

## 推送接口

给短信转发器、Android 通知转发、Python 脚本用。请求体是 `application/x-www-form-urlencoded`：

```bash
curl -X POST "http://192.168.x.x/api/push" \
  -d "code=8-2-3028" \
  -d "station=菜鸟驿站" \
  -d "phone=1234" \
  -d "token=pickup123"
```

也可以用仓库里的 Python 示例（只依赖标准库）：

```powershell
python firmware\tools\push_example.py --host 192.168.x.x ^
  --code 8-2-3028 --station 菜鸟驿站 --phone 1234 --token pickup123
```

返回：

```json
{"ok":true,"id":1}
```

字段：

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `code` | 是 | 取件码，只允许字母、数字、`-` `_` `/` `.` |
| `station` | 否 | 驿站/柜机名称，最长 47 字节 |
| `phone` | 否 | 手机号后四位；传 11 位手机号也会只保留后四位 |
| `token` | 是 | 必须等于 `firmware/main/config.h` 里的 `PUSH_TOKEN` |

修改 token：

```c
#define PUSH_TOKEN "换成你自己的随机串"
```

其他接口：

| 方法 | 路径 | 用途 |
| --- | --- | --- |
| GET | `/api/codes` | 读取全部取件码 JSON |
| POST | `/api/add` | 网页添加（不需要 token） |
| POST | `/api/push` | 外部推送（需要 token） |
| POST | `/api/pick` | `id=1&picked=1` 标记已取；`picked=0` 恢复 |
| POST | `/api/delete` | `id=1` 删除 |
| POST | `/api/clear_picked` | 清空已取 |

## 项目结构

```text
PickupCode/
├─ firmware/
│  ├─ main/
│  │  ├─ main.c            Wi-Fi / SNTP / 屏幕任务
│  │  ├─ web_server.c      HTTP 服务和 API
│  │  ├─ code_store.c      NVS 持久化、去重、标记已取
│  │  ├─ ui.c              400×300 墨水屏排版
│  │  ├─ epd_uc8176.c      UC8176 驱动
│  │  ├─ gfx.c             1bpp 绘图
│  │  ├─ fonts.c           生成的点阵字库
│  │  └─ config.h          引脚、Wi-Fi、token、mDNS 主机名、业务上限
│  ├─ main/idf_component.yml  espressif/mdns 依赖
│  ├─ data/index.html      网页界面（SPIFFS）
│  ├─ tools/gen_fonts.py   字库子集生成脚本
│  ├─ tools/push_example.py 推送示例脚本
│  └─ partitions.csv       app 2 MB + SPIFFS 1 MB
└─ README.md
```

## 字库说明

墨水屏不是浏览器，只能显示 `fonts.c` 里存在的字形。当前字库覆盖：

- 固定 UI 文案（含“喵”）；
- 数字、大小写字母、`- _ . / :`；
- 常见驿站名用字。

字库由 `tools/gen_fonts.py` 生成：16px 用 `ZhengGeDianHei-16`（正格点黑 16，SIL OFL 1.1）；32px 由 16px 字形整数 2 倍放大，保持像素对齐、不发虚。如果驿站名里有生僻字，会显示为空白。把新字符补进 `TEXTS`，重新生成：

```powershell
cd firmware
python tools\gen_fonts.py
idf.py build
```

网页端使用系统字体，不受这个子集限制。

## 数据与隐私

- 取件码保存在 ESP32 NVS，不经过云端。
- 推送接口需要 token；网页录入没有登录，依赖局域网隔离。
- 不要把 80 端口映射到公网；不要在公共 Wi-Fi 下长期运行。
- 取件后建议在网页标记已取或删除，减少屏幕长期展示敏感信息。

## 已知限制 / 下一步

- 还没有接短信/通知自动解析；目前是网页录入 + 通用 HTTP 推送。
- 网页没有账号体系，只适合可信局域网。
- mDNS 依赖客户端支持；Windows 解析不了 `pickup.local` 时用串口打印的 IP。
- 三色屏全屏刷新慢，频繁改码会排队合并刷新；这块三色屏不支持真正的窗口局刷，当前已关闭局刷路径。
- 顶部日期依赖 NTP；NTP 未同步时显示“日期未同步”。卡片里的“到达时间”是录入时间，不会每分钟变化。
- 下一步可以做一个 Android 通知转发器或本地 Python 解析服务，把短信里的取件码 POST 到 `/api/push`。

## 调研参考

早期调研结论保留在 Git 历史/相关文档中。可参考的同类项目：

- `yimeifun/ExpressPickupHelper`：Android 短信 + OCR，MIT。
- `CorvinYu/parcel-SMU`：Android 短信/通知解析、驿站/柜机分类，MIT。
- `chenxuuu/sms_forwarding`：ESP32-C3 + 4G 模块收短信并转发，MIT。
- `ugomeda/esp32-epaper-display`：服务器渲染 + ESP32 拉取显示的架构参考。

这些项目都不直接提供“ESP32 取件码屏”，本项目只复用显示/存储/接口思路，不复用无许可证代码。
