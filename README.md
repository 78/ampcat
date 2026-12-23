# AmpCat

USB-C 电流测量与调试工具。硬件和外壳按版本独立维护，固件与 Web 前端分别放在 `firmware/` 和 `web/`。

| 硬件 | 状态 | 订单原编号 | 配套外壳 | Git 标签 |
| --- | --- | --- | --- | --- |
| [v1.0](hardware/v1.0/README.md) | 已下单 | 4L-I P70B（IP70B） | [v1.0](enclosure/v1.0/README.md)（原 4L-G，待试装） | `v1.0` |

## v1.0 生产与装配

| 用途 | 文件 |
| --- | --- |
| PCB 制造 | [Gerber ZIP](hardware/v1.0/production/AmpCat_I_P70B_GERBER.zip) |
| 双面贴片 | [BOM](hardware/v1.0/production/AmpCat_I_P70B_BOM.xlsx) · [CPL 坐标表](hardware/v1.0/production/AmpCat_I_P70B_CPL.xlsx) |
| 分板与检查 | [分板说明和原始检查记录](hardware/v1.0/README.md) · [四颗 IC 方向](hardware/v1.0/check/four-IC.tsv) |
| 源文件 | [嘉立创 EDA 工程](hardware/v1.0/ampcat/AmpCat_I_P70B.eprj3) |
| 外观 | [从独立归档取回 3D 预览、渲染图和 Blender 工程](docs/ARCHIVE.md) |
| 外壳 | [4L-G 外壳设计](enclosure/v1.0/README.md) · [激光打标定位图](output/pdf/AC4G-01-Laser-Position.pdf) |

四层板，厚 0.8 mm，黑色阻焊、白色丝印，双面贴片。每个 70 × 70 mm 拼框内有一块小板，含 J1 舌片的外形尺寸为 36.875 × 13 mm。

请配套使用 [production](hardware/v1.0/production/) 中的三份文件。旧版 4L-H P70 的贴片坐标与本版不同。原编号保留在工程和生产文件名中，便于核对订单。

## 并行维护

1. 新版立项时新建独立目录。例如从 v1.0 开发 v1.1，先新建 `hardware/v1.1/`，只复制 v1.0 的完整 `ampcat/` 工程目录。打开新路径下的工程，核对版本标识后再编辑。
2. 在新版目录中重新导出 `production/` 及检查记录。大型预览和渲染文件单独备份。若沿用已有外壳，在上表引用对应版本。外壳改版时再新建 `enclosure/v1.1/`。
3. 在[变更记录](CHANGELOG.md)写明修改内容和验证状态。正式下单时提交该版工程和生产文件，并给对应提交打独立 Git 标签。复查旧订单时以该次标签中的文件为准。

## 历史资料

V1.1、V1.2、V1.2.1、V1.3 及四层 A 至 H 版的早期工程已与完整的 v1.0 资料一同保存在项目外的 `../ampcat-history.git`。当前仓库的 `v1.0` 标签对应精简工作版。可以[按需查看或导出历史文件](docs/ARCHIVE.md)，无需切换当前工作版本。

[项目规划](docs/PROJECT_PLAN.md)、[硬件规格](docs/HARDWARE_SPEC.md) 和 [固件与通信协议](docs/PROTOCOL_AND_WEBUI.md) 记录早期方案，供查阅设计历史。
