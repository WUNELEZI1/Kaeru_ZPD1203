# ZPD1203 (k69v1_64_k419) kaeru 适配

**语言：** [English](README.md) | [简体中文](README_zh-CN.md)

基于 [kaeru](https://github.com/R0rt1z2/kaeru) 的 **ZPD1203**
（`k69v1_64_k419`，联发科 **MT6768**）定制 LK payload。

<p align="center">
  <img src="board/zpd/wunelezi_headimage.jpg" width="180" alt="wunelezi 开机头像">
</p>

## 设备信息

| 项目 | 值 |
| --- | --- |
| 型号 | ZPD1203 |
| 板型 | `k69v1_64_k419` |
| SoC | MediaTek MT6768 |
| Bootloader | ARMv7 Little Kernel (LK) |
| LK 加载基址 | `0x4C400000` |
| LK 镜像大小 | `0xF3634` |
| 目标分区 | `lk_b` |
| 分区大小 | 2 MiB（`0x200000`） |

> [!CAUTION]
> 所有地址和字符串偏移都对应这台设备的 LK 版本。刷入为其他固件构建的镜像
> 可能导致设备变砖。刷机前务必备份原厂 `lk_b`，并确认可以恢复。

## 功能

### 开机画面

- 启动 banner 改为 `LK by wunelezi`
- 解锁提示改为 `your device is safe and wunelezi protect you`
- `Orange State` 改为 `Green State`
- 从 `assets` 子分区流式读取 640x640 RGB565 头像
- 自检文字：`ZPD1203 K69V1` / `MT6768 BOOT OK` / `KAERU WUNELEZI`
- 归档缺失时回退到 payload 内嵌的 96x96 小头像

### Fastboot 命令

| 命令 | 说明 |
| --- | --- |
| `oem help` | 列出全部 OEM 命令 |
| `oem about` | 构建、设备和作者信息 |
| `oem kaeru-version` | payload 版本 |
| `oem dmesg` | 最近 64 KiB 日志，UART 风格渲染 |
| `oem dmesg all` | 完整 256 KiB 环形缓冲 |
| `oem dmesg raw` | 最近 64 KiB，字节精确 hex |
| `oem dmesg raw all` | 完整环形缓冲，字节精确 hex |
| `oem dmesg follow [秒]` | 通过 INFO 滚动新增日志（默认 30 秒，`0` 为无限） |
| `oem dmesg stat` | 打印日志控制块指针，便于排查 |
| `oem dump <分区> [偏移] [长度]` | 分区 hexdump（单次最多 1 MiB） |
| `oem fetch <分区>` | 通过 kaeru 导出分区二进制 |
| `oem partitions` | 列出 GPT 分区 |
| `oem mem read <地址> [长度]` | 读取物理内存 |
| `oem screenshot` | 以 RGB565 hex 采样 framebuffer |
| `oem assets` | 列出归档条目、大小、偏移和 CRC32 |
| `oem asset <名字> [长度]` | 导出归档条目头部 |
| `oem fb` | framebuffer 地址、分辨率和采样像素 |

`oem dump` / `oem fetch` 支持不带槽位的分区名：`lk` 会优先解析为 `lk_b`，
再尝试 `lk_a`。

### PC 端工具

- `tools/dmesg_raw_to_txt.py`：把 `oem dmesg raw` 还原成字节精确日志
- `tools/screenshot_to_bmp.py`：把 `oem screenshot` 还原成 24 位 BMP

## 目录结构

```
board/zpd/
  board-k69v1.c          板级代码、命令和开机画面
  head_image.h           payload 内嵌的 96x96 回退头像（RGB565 RLE）
  wunelezi_headimage.jpg 640x640 归档头像的源图
  Kconfig                CONFIG_ZPD_K69V1
  Makefile
configs/zpd/
  k69v1_defconfig        地址、大小和功能开关
docs/
  PORTING.md             地址表、镜像布局和归档格式
  COMMANDS.md            命令示例
tools/                   PC 端解码工具
utils/                   构建期工具（头像、归档）
build-full.sh            构建并填满 2 MiB lk_b 分区
```

## 构建

在 Ubuntu 24.04 / WSL2 下测试通过。

```bash
sudo apt install build-essential gcc-arm-linux-gnueabihf python3-pip
./setup.sh
```

`setup.sh` 会安装 `utils/patch.py` 需要的 Python 依赖。如果缺少 Pillow：

```bash
python3 -m pip install --user Pillow
```

### 只构建 payload

```bash
./build.sh k69v1 /path/to/lk_b.img
# -> k69v1-kaeru.bin
```

### 构建完整 2 MiB 分区镜像

```bash
./build-full.sh /path/to/lk_b.img
# -> k69v1-kaeru-full.bin（0x200000 字节）
```

`build-full.sh` 会执行 `build.sh`，生成包含 640x640 头像的 `assets` 归档，
追加到 `kaeru` 后面，并补齐到 2 MiB。结束时打印 SHA256。

## 刷入

```bash
adb reboot bootloader
fastboot flash lk k69v1-kaeru-full.bin
fastboot reboot
```

刷入后验证：

```bash
fastboot oem about
fastboot oem assets
fastboot oem fb
fastboot oem dmesg
```

## 资产归档

`lk_b` 尾部是一个 `KRA1` 归档：

| 条目 | 说明 |
| --- | --- |
| `portrait.rle` | 640x640 RGB565 RLE，前 8 字节为宽高 |
| `font16.bin` | 16x16 ASCII 点阵字体 |
| `credits.txt` | 构建/作者说明 |
| `filler.dat` | 确定性填充，使归档刚好结束于 `0x200000` |

RLE 记录格式为 `[count, lo, hi]`，像素为小端 RGB565。
`utils/gen_assets.py` 可以从任意正方形 JPEG 重新生成归档。

## 注意

- `CONFIG_BOOTLOADER_SIZE=0xF3634` 和 `configs/zpd/k69v1_defconfig` 中的所有
  地址都对应已测试的 LK 版本。换固件前必须重新做签名扫描。
- stage1 最多接受 128 KiB payload，当前约 41 KiB，还有空间继续加功能。
- `oem dmesg` 直接读取 `lk_log_store()` 使用的全局变量；
  如果日志布局变化，用 `oem dmesg stat` 打印指针排查。
- framebuffer 默认按 RGB565 处理。如果开机头像花屏，把
  `board/zpd/board-k69v1.c` 里的 `CFG_FB_BPPX` 改为 `4` 后重编。

## 致谢

- [kaeru](https://github.com/R0rt1z2/kaeru)：Roger Ortiz 及贡献者提供的
  payload 框架、stage1 加载器和构建系统。
- ZPD1203 适配、地址定位、开机头像和附加命令：**wunelezi**。

## 许可证

AGPL-3.0，详见 [LICENSE](LICENSE)。本仓库是 kaeru 的修改版本，保留上游
许可证和版权声明。
