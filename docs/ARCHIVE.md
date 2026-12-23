# 取回 AmpCat 完整工程与历史版本

日常仓库从精简的 `v1.0` 开始，保留 EDA 工程、Gerber、BOM、CPL、检查记录、外壳加工文件和建模脚本。

旧仓库在同级目录 `../ampcat-history.git`。它与项目在同一台 Mac 上，备份或迁移时需一并复制。以下命令从项目根目录执行，仅读取旧仓库。

| 独立归档中的位置 | 内容 |
| --- | --- |
| `assets-v1.0`（`67d36ac`） | 缺少生成脚本的 PCB 三维工程及预览、早期概念图，以及原始工程压缩包和校验清单 |
| `main`（`e475d33`） | 精简前的完整项目，含原始 ZIP、3D、装配 STEP、渲染图及设计图片 |
| 原标签 `v1.0`（`9c28da2`）下的 `_archive/` | 早期 V1.1、V1.2、V1.2.1、V1.3 和四层 A 至 H 版 |

## 取回无法直接重建的资料

仅克隆 GitHub 上的精简仓库无法取回这些资料。请在存有 `../ampcat-history.git` 的电脑上操作。以下命令将 8 个原文件导出到新的临时目录，逐项校验并显示导出路径。

```sh
dest=$(mktemp -d) &&
  git --git-dir=../ampcat-history.git archive assets-v1.0 | tar -xf - -C "$dest" &&
  (cd "$dest" && shasum -a 256 -c SHA256SUMS) &&
  printf '%s\n' "$dest"
```

## 导出完整 v1.0 项目

下面的命令新建临时目录并输出路径，不会覆盖当前工程。

```sh
dest=$(mktemp -d) && git --git-dir=../ampcat-history.git archive main | tar -xf - -C "$dest" && printf '%s\n' "$dest"
```

仅需要部分文件时，在 `archive main` 后追加以下任一路径。

- `hardware/v1.0/3D` 包含 Blender 源文件、渲染图和离线预览。
- `hardware/v1.0/AmpCat-4L-I-P70B.zip` 是原工程包，内含原校验清单。
- `enclosure/v1.0` 包含外壳装配模型、图像、网页及加工压缩包。
- `docs/images` 包含早期产品概念图。

## 查阅早期版本

```sh
git --git-dir=../ampcat-history.git ls-tree --name-only v1.0:_archive/hardware
git --git-dir=../ampcat-history.git show v1.0:_archive/hardware/M1_PINOUT_AND_SCHEMATIC_GUIDE.md
git --git-dir=../ampcat-history.git show v1.0:_archive/hardware/BOM_V1.1_LCSC.csv
git --git-dir=../ampcat-history.git show v1.0:_archive/hardware/BOM_V1.2_LCSC.csv
```

如需旧版 V1.2 的生产包，将上方导出命令的 `archive main` 换成 `archive v1.0 _archive/hardware/production_v1_2`。
