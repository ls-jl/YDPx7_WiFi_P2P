# 词典笔 WiFi 模块调研报告

## 设备信息

| 项目 | 值 |
|---|---|
| 设备 | YoudaoDictionaryPen-794 |
| 内核 | Linux 5.10.160 (aarch64) |
| WiFi 芯片 | BES2600（百世威，SDIO ID: BE57:2002） |
| 驱动 | `bes2600_wlan` |
| 固件版本 | WSM 409.82 |
| 接口 | `wlan0`（MAC: 60:7d:09:98:b7:19） |

---

## WiFi 能力总览

### 支持的接口模式

- `managed`（STA）
- `AP` / `AP/VLAN`
- `P2P-client`
- `P2P-GO`
- `P2P-device`
- `IBSS`
- `monitor`

### 接口并发限制

同时最多 2 个接口，且只能用 **1 个信道**：

```
#{ managed } <= 2, #{ AP, P2P-client, P2P-GO } <= 1, total <= 2, #channels <= 1
```

典型可用组合：`managed + P2P-GO`、`managed + AP`

### 频段支持

- **2.4 GHz**：ch 1–13（20 dBm），HT20/HT40
- **5 GHz**：ch 36–64（需 DFS），ch 149–165（无限制）

---

## P2P 支持

**完全支持**，驱动内核层已实现 `P2P-client`、`P2P-GO`、`P2P-device`。

系统预装了 `wpa_cli`、`wpa_supplicant`，可直接使用：

```bash
# 搜索附近 P2P 设备
wpa_cli -i wlan0 p2p_find

# PBC 方式连接
wpa_cli -i wlan0 p2p_connect <peer_mac> pbc

# 以 P2P-GO 身份监听
wpa_cli -i wlan0 p2p_group_add
```

---

## Hostap（软 AP）支持

**完全支持**，`hostapd` / `hostapd_cli` 已预装于 `/sbin/`，配置模板位于 `/etc/hostapd.conf`（`interface=wlan0`，使用 nl80211 驱动）。

```bash
# 启动 AP（需先编辑 /etc/hostapd.conf 配置 SSID、密码、channel）
hostapd -B /etc/hostapd.conf
```

---

## 发射功率调节

**支持**，驱动声明 `Device supports per-vif TX power setting`。

```bash
# 固定到指定功率（单位 mBm = dBm × 100）
iw dev wlan0 set txpower fixed 2000   # 20 dBm
iw dev wlan0 set txpower fixed 1500   # 15 dBm

# 恢复自动
iw dev wlan0 set txpower auto
```

---

## 5GHz 问题排查与解决

### 问题现象

设备出厂时 5GHz 全部信道均带有 `(no IR)` 标志，无法作为 AP / P2P-GO 发起端：

```
* 5180 MHz [36] (20.0 dBm) (no IR)
* 5745 MHz [149] (20.0 dBm) (no IR)
...
```

### 根本原因

内核编译开启了 `CONFIG_CFG80211_REQUIRE_SIGNED_REGDB`，需要 `regulatory.db` + `regulatory.db.p7s` 两个文件配对才能加载监管数据库。

设备 `/lib/firmware/` 目录中**缺少这两个文件**，内核日志报错：

```
platform regulatory.0: Direct firmware load for regulatory.db failed with error -2
cfg80211: failed to load regulatory.db
```

内核因此退回到 world domain（`country 00`），world domain 将全部 5GHz 频段标记为 `PASSIVE-SCAN`，禁止主动发射。

### 解决步骤

**1. 从 kernel.org 下载官方监管数据库**

```bash
curl -L -o /tmp/regulatory.db \
  "https://git.kernel.org/pub/scm/linux/kernel/git/sforshee/wireless-regdb.git/plain/regulatory.db"

curl -L -o /tmp/regulatory.db.p7s \
  "https://git.kernel.org/pub/scm/linux/kernel/git/sforshee/wireless-regdb.git/plain/regulatory.db.p7s"
```

**2. 将根文件系统重新挂载为可写**

```bash
adb shell 'mount -o remount,rw /dev/mmcblk0p9 /'
```

**3. 推送文件到设备**

```bash
adb push /tmp/regulatory.db /lib/firmware/regulatory.db
adb push /tmp/regulatory.db.p7s /lib/firmware/regulatory.db.p7s
```

**4. 重新加载 WiFi 驱动模块（传入 CN 国家码）**

```bash
adb shell 'rmmod bes2600 mac80211 cfg80211; \
  insmod /system/lib/modules/cfg80211.ko ieee80211_regdom=CN; \
  insmod /system/lib/modules/mac80211.ko; \
  insmod /system/lib/modules/bes2600.ko'
```

**5. 验证**

```bash
adb shell 'iw reg get'
# → country CN: DFS-FCC

adb shell 'iw phy phy0 info | grep "5[0-9]\{3\}"'
# → no IR 标志消失，ch149-165 功率升至 30 dBm
```

### 解决后的 5GHz 信道状态

| 信道 | 频率 | TX 功率 | 备注 |
|---|---|---|---|
| ch 36–64 | 5180–5320 MHz | 20 dBm | 可用，需 DFS CAC（约 60s） |
| **ch 149–165** | **5745–5825 MHz** | **30 dBm** | **完全可用，无需 DFS，推荐** |

### 持久化

`regulatory.db` 和 `regulatory.db.p7s` 已写入 `/lib/firmware/`，重启后文件保留。  
但 cfg80211 默认参数仍为 `ieee80211_regdom=00`，重启后需重新设置国家码：

```bash
# 临时生效
iw reg set CN

# 或写入启动脚本（路径视系统而定）
echo "iw reg set CN" >> /etc/profile
```

---

## Mesh 聊天原型测试结果

### 测试环境

| 设备 | 序列号 | IP | 角色 |
|---|---|---|---|
| 词典笔 A | MEB0400008900794 | 192.168.88.1 | hostapd AP |
| 词典笔 B | MEA2300009007113 | 192.168.88.2 | wpa_supplicant STA |

网络层：5GHz ch149 / HT40 / WPA2，Ping RTT 6–9ms

### 测试结论

| 功能 | 结果 |
|---|---|
| 节点发现（UDP 定向广播 `192.168.88.255`） | ✅ 双向，2s 内发现 |
| 消息投递（TCP 单播 port 9998） | ✅ 双向，中文正常 |
| 消息去重（seen_msgs cache） | ✅ 自身发送不重复显示 |
| 泛洪转发（TTL 递减） | ✅ 代码已就绪，三节点可验证 |

### 实测日志

```
# 设备 B（113）侧
[20:21:56] ** Pen-794 (192.168.88.1) 上线
[20:22:12] [我发送]: 你好，我是113
[20:22:25] Pen-794: 收到！我是794，信号测试成功

# 设备 A（794）侧
[20:22:13] ** Pen-113 (192.168.88.2) 上线
[20:22:31] Pen-113: 你好，我是113
[20:22:43] [我发送]: 收到！我是794，信号测试成功
```

### IBSS 未能打通的原因

BES2600 驱动在 IBSS 模式下不会自动填充 station table，导致单播 ARP 帧被丢弃，`ping` 始终 100% 丢包。最终改用 **hostapd AP + wpa_supplicant STA** 模式承载网络层，mesh 协议层完全按预期运行。

---

## 推荐方案：5GHz P2P / AP

建议使用 **ch 149（5745 MHz）**，功率 30 dBm，无 DFS 限制：

```bash
# 以 P2P-GO 启动，指定 5GHz 信道
wpa_cli -i wlan0 p2p_group_add freq=5745

# 或配置 hostapd 使用 5GHz
# 在 /etc/hostapd.conf 中设置：
# channel=149
# hw_mode=a
```
