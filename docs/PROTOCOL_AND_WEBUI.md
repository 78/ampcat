# AmpCat 固件架构、WebUSB 通信协议与浏览器端设计（V1.2）

> 历史设计文档。当前已下单版本为 [4L-I P70B](../README.md)，本文仅供参考。

本文档定义 AmpCat V1.2（`CH32V305GBU6`）裸机固件的 32 KB SRAM 内存预算、10 kSPS 6 通道 ADC DMA 采样与三档滞回换挡、**程控供电（`0 V / 3.3 V / 3.7 V / 5.0 V` + 冷重启 + 快速过流切断）**、**三态 `USB 2.0 / UART4 / High-Z` 复用与毫秒级电流-串口日志同步打标**，以及免驱 WebUSB 二进制协议与 Chrome 前端交互规范。

---

## 1. 固件架构与 32 KB SRAM 精确预算（V1.2）

`CH32V305GBU6` 具备 144 MHz RISC-V4F（硬件 FPU）、128 KB Flash 与 32 KB SRAM，纯裸机 + DMA 架构下内存分配宽裕：

| 内存用途 | 占用大小 | 说明 |
| :--- | :---: | :--- |
| **ADC DMA 双缓冲（Ping-Pong）** | `~2.4 KB` | 10 kSPS × **6 通道** × 2 B × 每半段 100 点（10 ms 批量处理 + 100 µs 级硬件过流快检） |
| **USBHS Bulk 发送双缓冲** | `4.0 KB` | 2 × 2 KB，480 Mbps 高速 Bulk 传输实时电流流 + UART4 控制台流 |
| **UART4 DMA 收发环形缓冲** *(V1.2)* | `2.5 KB` | `2 KB` RX DMA 环形缓冲（带毫秒/100 µs 时间戳行切分）+ `512 B` TX 缓冲（最高支持 `2 Mbps` 波特率） |
| **片内 10 分钟黑匣子环形缓存** | **`3.6 KB`** | `600 秒 × 6 字节/秒`（`uint16_t min, avg, max`，带档位指数编码） |
| **USB 协议栈与命令缓冲** | `~2.0 KB` | Vendor-Specific WebUSB + WCID 描述符、EP0/EP1 收发 |
| **换挡/电源/冷插座状态机与校准表** | `~1.5 KB` | 三档校准系数、程控电压/OCP 状态、CC/SBU 插入去抖状态机 |
| **C 栈空间（Stack）** | `4.0 KB` | 裸机中断与主循环充裕安全余量 |
| **总计占用 / 剩余余量** | **`~20.0 KB` / `~12.0 KB`** | 无需外挂 SPI Flash，保持超高可靠性与零额外体积 |

---

## 2. 冷插座（Cold-Socket）、程控电源与过流保护状态机（V1.2 新增）

### 2.1 上电与插拔四态真值表（`(CC_ATTACH, SBU_DET_N)`）

固件按 `(CC_ATTACH, SBU_DET_N)` 完整四态真值表执行冷插座状态机（**合格猫尾线按图纸两根 `CC` 悬空、`SBU` 接地，插入后为 `(0, 0)`，固件严禁要求 `CC_ATTACH == 1` 才允许辅助供电**）：

| `(CC_ATTACH, SBU_DET_N)` | 去抖时间 | 状态定义 | 固件强制动作与安全边界 |
| :---: | :---: | :--- | :--- |
| **`(0, 1)`** | `50 ms` *(拔出)* | **空载冷插座待机**<br>*(Cold-Socket Standby)* | `EN_5V = 0` (`R22` 下拉)、`EN_LDO = 0` (`R23` 下拉)、`USB_OE_N = 1` (`R24` 上拉 → `D+/D-` 高阻)；`U13 (SN74LVC1G02)` 硬件输出 `QOD_EN = NOR(0,0) = 1`，导通 `Q5 + R25 (1 kΩ)` 将 `VBUS_SW` 泄放钳在 `0.000 V`（即使外部意外反灌 `5 V`，`R25` 功耗仅 `25 mW < 62.5 mW` 额定值，不会烧毁）。 |
| **`(1, 1)`** | `120 ms`<br>*(`tCCDebounce`)* | **标准 USB-C 设备接入**<br>*(或仅含 `Ra` 的 E-Marker 空线)* | **低压辅助分支 `EN_LDO` 始终硬锁为 `0`**。当 `auto_policy = 1`（默认）时：先置 `USB_SEL = 0, USB_OE_N = 0`（接通 `CH334F` 480 Mbps USB 2.0 透传），再置 `EN_5V = 1`（`U13` 瞬时关断 `Q5` 泄放，`U10` 按 `C27 = 10 nF` 约 `17.7 ms` 软启动输出标准 `5.0 V`）；当 `auto_policy = 0` 时保持 `0.000 V` 待用户手动确认。<br>⚠️ **仅 `Ra` 空线说明**：带电子标记（E-Marker，仅 `Ra ≈ 1 kΩ` 无 `Rd`）的空线也会拉低 `CC_OR` 使 `Q7` 稳定导通为 `(1, 1)`（去抖无法区分两个稳定电平），在 `auto_policy = 1` 下会触发默认 `5.0 V`（不会触发 `3.3 V / 3.7 V`）；需空线零电压的场景请在 WebUI 设为 `auto_policy = 0`。 |
| **`(0, 0)`** | `20 ms` | **「猫尾调试线」专线待命**<br>*(Cat-Tail Probe Standby)* | 立即进入**防烧锁定待命**：保持 `EN_5V = 0, EN_LDO = 0`（输出 `0.000 V`），自动将 `U11` 预设为 `UART4` 通路（`USB_SEL = 1`，上电或启用终端前保持 `USB_OE_N = 1` 防倒灌），猫爪 RGB 呈**琥珀黄双闪待命**，并在 WebUI 弹出 `3.3 V / 3.7 V (LiPo) / 5.0 V` 选压栏，**必须经用户明确选压确认后才允许上电输出**！ |
| **`(1, 0)`** | `20 ms` | **异常组合保护锁死**<br>*(Invalid / Fault Combo)* | `CC` 下拉与 `SBU` 接地同时出现属于非标线材或短路故障：强制保持 **`EN_5V = 0, EN_LDO = 0, USB_OE_N = 1` 双关断锁死**（拒绝自动与手动上电），猫爪 RGB 红灯快闪告警并在 `attach_flags` 上报 `ATTACH_FAULT_10`，直至拔出恢复 `(0, 1)`。 |

### 2.2 电压切换先断后通（Break-Before-Make）、`0.20 V` 残压节点与一键冷重启
- **严禁 `EN_5V` 与 `EN_LDO` 同时为 `1`（明确残压采样节点、`5.0 ms` RC 常数与超时双关断）**：
  1. **物理采样节点与阈值换算**：`VADC_IN`（`PA5 / ADC_IN5`）由 `R19 (100 kΩ) / R20 (100 kΩ)` 对采样链上游 **`VBUS_SW`** 做 `2:1` 分压，并与 `C13 (100 nF)` 构成 `τ = (R19 ∥ R20) × C13 = 50 kΩ × 100 nF = 5.0 ms` 的滤波时间常数；因此 **`VBUS_SW < 0.20 V` 精确对应 ADC 引脚 `VADC_IN < 0.10 V`**（以 `PA6` 实测 `VREF_3V0 = 3.000 V` 实时换算，标称 `3.30 V / 12-bit` 下约为 `ADC_raw < 124`）。
  2. **兼顾分流链下游 `J2 VBUS_OUT` 大电容负载的切轨时序**：切换任意非零供电轨（`5.0 V ↔ 3.7 V ↔ 3.3 V`）时，固件强制执行：
     - **Step A（先断数据与双电源）**：置 `USB_OE_N = 1`（`D+/D-` 高阻防倒灌）、`EN_5V = 0, EN_LDO = 0`（`U13` 硬件自动导通 `Q5 + R25 = 1 kΩ` 泄放），同时保持 `EN_HIGH = 1`（维持 `Q2` 旁路 `R2 + R3`，减小 `J2 VBUS_OUT` 到 `VBUS_SW` 分流链泄放压差）；
     - **Step B（残压达标 + `≥ 20 ms` 稳定保持）**：实时监测 `VADC_IN < 0.10 V`（即 `VBUS_SW < 0.20 V`），并要求该条件**连续满足 `≥ 20 ms`（`4τ`）**，确保 RC 滤波延迟与分流链另一侧 `J2 VBUS_OUT` 上的大电容残压同步跌破 `0.20 V`（`1 kΩ` 放板上 `10 µF` 约需 `32 ms`，带 `100 µF` 外部电容约 `354 ms`）；
     - **Step C（超时双关断保护或安全合闸）**：若断电后超过 **`500 ms`**（大容性负载配置上限 `1,000 ms`）仍未达到连续 `20 ms` 的 `VADC_IN < 0.10 V` 判据（如下游带电反灌），固件**立即中止切轨，强制保持 `EN_5V = 0 && EN_LDO = 0` 双关断锁死**并上报 `RAIL_DISCHARGE_TIMEOUT` 故障事件；仅在达标后才先切换 `VSEL_3V8` 稳定 `1 ms`，再单独置目标使能位（`EN_5V` 或 `EN_LDO`）为 `1`。
- **一键硬冷重启（`PULSE_COLD_REBOOT`）**：支持设定断电持续时间 `T_off`（`50 ms ~ 10,000 ms`，默认 `200 ms`），断电瞬间同时将 `FSUSB42` 置为 `Hi-Z`（防止 `D+/D-` 寄生倒灌给被测 MCU 续命导致假复位！）并激活 `1 kΩ` QOD 将被测板电容放至低残压，到时后精准重上电并在电流波形上打下 **`[REBOOT]`** 时间戳标记。
- **可编程快速软件过流切断（Fast DMA OCP Cutoff）**：在 10 kSPS ADC 采样流中断内逐样本比对电流与用户设定的 `ocp_limit_ma`（例如调裸板时设为 `120 mA`，LDO 档持续上限 `300 mA`，5 V 档默认 `3,000 mA`）及连续点数阈值 `ocp_samples`（单点采样周期 `100 µs` + RC 滤波约 `33 µs`，总关断响应约 `150 ~ 250 µs`），超限立即在中断内拉低 `EN_5V = 0, EN_LDO = 0` 锁死输出并上报 `OCP_TRIPPED` 告警帧。

---

## 3. USB 二进制通信协议（V1.2 向后兼容扩展，`EP1 Bulk`）

### 3.1 下行控制指令（Host → AmpCat，`EP1_OUT`，包头 `[0xAA, 0x55, cmd, len]`）

| `cmd` | 名称 | Payload 参数说明 |
| :---: | :--- | :--- |
| `0x01` | `GET_INFO` | 读取固件/硬件版本（`V1.2`）、校准表、当前 `VOUT` 模式、`CC_ATTACH / SBU_DET_N` 状态与 `OCP` 配置 |
| `0x02` | `GET_BLACKBOX` | 拉取片内最近 10 分钟（600 秒）`[Min, Avg, Max]` 历史包络 |
| `0x03` | `SET_STREAM` | 开启/关闭实时电流波形流（`0=停`, `1=1 kSPS`, `2=10 kSPS`） |
| `0x04` | `CALIBRATE_ZERO` | 执行三档空载归零校准并写入内部 Flash |
| `0x05` | `CALIBRATE_GAIN` | 指定档位（`0=µA / 1=mA / 2=A`）斜率校准并写入内部 Flash |
| `0x06` | `SET_LED` | 调节猫爪 RGB 亮度与灯语模式 |
| `0x07` | `CLEAR_BLACKBOX` | 清空片内 10 分钟历史缓冲 |
| **`0x08`** | **`SET_VOUT_MODE`** *(V1.2)* | `[mode, auto_policy]`：`mode` = `0 (OFF 0V)` / `1 (3.3V LDO, 3.273V)` / `2 (3.7V LiPo LDO, 3.680V)` / `3 (5.0V Switch)`；`auto_policy` = 标准 C 口插入是否自动上 5V |
| **`0x09`** | **`PULSE_COLD_REBOOT`** *(V1.2)* | `[uint16_t off_ms, uint8_t hiz_data]`：执行一次 `off_ms` 毫秒彻底断电快放 + `D+/D-` 高阻隔离冷重启 |
| **`0x0A`** | **`SET_OCP_CONFIG`** *(V1.2)* | `[uint8_t enable, uint32_t limit_100na, uint16_t delay_100us]`：配置可编程过流硬件切断阈值与滤波时间 |
| **`0x0B`** | **`SET_DATA_MUX`** *(V1.2)* | `[uint8_t mux_mode, uint32_t baudrate]`：`0 = Hi-Z 纯供电` / `1 = USB 2.0 HS 透传` / `2 = UART4 串口终端`（如 `115200` ~ `2000000` bps）/ `3 = 2-Ch GPIO 边沿打标` |
| **`0x0C`** | **`UART_TX_DATA`** *(V1.2)* | `[raw_bytes...]`：从 WebUI 串口终端向被测设备 `UART4_TX` 发送指令/文本 |

### 3.2 上行数据帧（AmpCat → Host，`EP1_IN`）

除原有的 `0xAC01`（实时电流电压流，在包头保留位附带当前 `vout_mode / mux_mode / attach_flags / ocp_tripped` 状态字）、`0xAC02`（黑匣子历史）、`0xAC03`（指令应答）外，V1.2 新增 **`0xAC04` 时间戳对齐串口/事件帧**：

```c
// V1.2 新增：微秒/毫秒级与电流波形同源时钟对齐的 UART4 日志 & 逻辑事件帧
typedef struct __attribute__((packed)) {
    uint16_t magic;        // 0xAC04 (UART4 日志块或 GPIO 逻辑边沿打标事件)
    uint16_t seq;          // 递增序号
    uint32_t timestamp_ms; // 与 0xAC01 完全同源的设备毫秒时间戳！
    uint16_t sub_100us;    // 0..9 (精确到 100 µs 采样点索引，实现单个 ADC 采样点级对齐！)
    uint8_t  event_type;   // 0 = UART_RX 字节流, 1 = GPIO 边沿标记(D+/D-), 2 = 电源/重启/OCP 系统事件
    uint8_t  data_len;     // 后续 payload 字节数 (1 ~ 240)
    uint8_t  payload[];    // UART 文本字节或事件详情
} ampcat_event_pkt_t;
```

---

## 4. Chrome 网页看板 V1.2 新增交互能力（`web/`）

1. **顶部程控电源与数据通路控制台**：
   - **四档一键供电胶囊**：`OFF (0V 快放)` · `3.3V MCU` · `3.7V LiPo` · `5.0V USB` + **`↻ 冷重启 (200ms)`** 按钮 + **可调电子保险丝（OCP）滑块**；
   - **三态数据线开关**：`USB 2.0 透传` · `Pure Power (D+/D- 高阻)` · `UART 串口 / 打标`；
   - **线缆状态徽章**：实时显示 `USB-C 设备已插入` / `🐾 猫尾调试线已接入（防烧保护生效）` / `空载冷插座`。
2. **电流波形 × 串口终端「双向联动时光机」**：
   - 波形下方可展开免驱 **WebUSB 串口终端面板**，每一行被测设备打印的日志（如 `[WiFi] TX start`、`[BLE] enter deep sleep`）均携带 `100 µs` 级硬件同源时间戳，自动在上方功耗曲线上渲染垂直事件旗标；
   - **点击任意串口日志 → 功耗波形自动居中高亮该瞬间的电流尖峰**；**框选任意异常功耗毛刺 → 串口终端自动滚动定位到该毫秒打印的代码日志**！
