# B0.1 + LCD10 配置修改说明

## 硬件配置

### 主控与存储
- **主控**: F1C200s
- **DDR**: 64MB (DDR1)
- **NAND Flash**: MX35LF1GE (通过SPI0连接，PC0-PC3)

### SSD2828屏幕转换芯片
- **型号**: SSD2828QN4R
- **工作模式**: 3线24位SPI (PS0/PS1下拉)
- **屏幕分辨率**: 800x1280 (LCD10)
- **输出**: DSI 4-lane

#### SSD2828引脚接线
| SSD2828引脚 | F1C200s GPIO | 功能 |
|------------|--------------|------|
| CSX | PE7 | SPI片选 |
| SDI | PE8 | SPI数据输入 |
| SCK | PE9 | SPI时钟 |
| SDO | PE10 | SPI数据输出(可选) |
| RESET | PA2 / TPX2 | 复位(外置上拉，与触摸 X2 网络复用) |
| D1-D11, D13-D17 | PD1-PD11, PD13-PD17 | RGB数据线 |
| PCLK | PD18 | 像素时钟 |
| DEN | PD19 | 数据使能 |
| HSYNC | PD20 | 水平同步 |
| VSYNC | PD21 | 垂直同步 |

### WiFi模块
- **型号**: XR819
- **接口**: SDIO (PF0-PF5)
- **中断**: WIRQ -> PE3
- **复位**: RSTN -> PE2

## 主要修改内容

### 1. flash.py - NAND直接刷机支持
**文件**: `flash.py`

将默认刷机方式从SD卡改为NAND Flash：
```python
flash_nand(
    "B0.1",           # 设备版本
    "LCD10",          # 屏幕型号
    {
        "uboot": "output/images/u-boot-sunxi-with-nand-spl.bin",
        "boot": "output/images/boot.itb",
        "rootfs": "output/images/rootfs_ubi.img",
    },
    flags=FLAG_WIPE_USERDATA,
)
```

### 2. uEnv.txt - 设备标识配置
**文件**: `board/rhodesisland/epass/uEnv.txt`

更新设备标识：
```
device_rev=B0.1
screen=LCD10
```

### 3. 设备树配置

#### 3.1 创建B0.1专用DTS
**文件**: `board/rhodesisland/epass/devicetree/linux/base/devicetree-B0.1.dts`

包含：
- SSD2828 GPIO引脚定义 (PA2 + PE7/8/9/10)
- 800x1280屏幕时序参数
- SSD2828初始化序列（基于F1C-test.txt）
- 启用MIPI桥接模式

#### 3.2 修改通用DTSI
**文件**: `board/rhodesisland/epass/devicetree/linux/base/epass_common.dtsi`

关键修改：
1. **禁用SPI1硬件控制器**（SSD2828使用GPIO软件模拟）
2. **禁用MMC0**（TF卡槽已移除，PF口用于WiFi）
3. **添加LCD引脚定义**（不含PD19 DE信号）

```dts
&spi1 {
    status = "disabled";  /* SSD2828使用GPIO bit-banged SPI */
};

&mmc0 {
    status = "disabled";  /* SD卡槽已移除 */
};
```

### 4. U-Boot SSD2828驱动

#### 4.1 创建新Patch
**文件**: `board/rhodesisland/epass/patch/uboot/0014-ssd2828-b01-lcd10.patch`

实现功能：
- **完全参照F1C-test.txt的24位3线SPI协议**
- GPIO软件模拟SPI（不使用硬件SPI控制器）
- 完整的SSD2828初始化序列：
  1. 读取芯片ID验证 (0xB0寄存器应返回0x2828)
  2. 配置时序参数 (VICR1-6)
  3. PLL配置
  4. Sleep Out命令 (0x11)
  5. Display On命令 (0x29)
  6. ILI9881解锁序列
  7. 启动Video BIST测试模式

关键代码逻辑：
```c
// 24位SPI发送格式
send_bits(0x700000 | reg, 24);   // 写寄存器地址
send_bits(0x720000 | data, 24);  // 写数据
send_bits(0x73, 8);              // 读命令前缀

// B0.1特定GPIO分配
cs.gpio  = SUNXI_GPE(7);  // PE7
sdi.gpio = SUNXI_GPE(8);  // PE8
sck.gpio = SUNXI_GPE(9);  // PE9
sdo.gpio = SUNXI_GPE(10); // PE10
rst.gpio = SUNXI_GPA(2);  // PA2/TPX2
```

#### 4.2 检测机制
在`do_srgn_st7701init()`中添加B0.1检测：
```c
const char *model = fdt_getprop(blob, 0, "model", NULL);
if (model && strstr(model, "B0.1")) {
    // 使用B0.1专用SSD2828初始化流程
    ssd2828_init_b01(&ssd2828_b01);
}
```

### 5. Defconfig更新
**文件**: `board/rhodesisland/epass/rhodesisland_epass_defconfig`

更新内核DTS路径以包含B0.1配置：
```
BR2_LINUX_KERNEL_CUSTOM_DTS_PATH="... devicetree-B0.1.dts"
```

## SSD2828初始化序列详解

基于F1C-test.txt的完整初始化流程：

### 阶段1: 基础配置
```
0xB1 = 0x0614  (VSYNC/HSYNC长度)
0xB2 = 0x1646  (VBP/HBP)
0xB3 = 0x1046  (VFP/HFP)
0xB4 = 800     (水平分辨率)
0xB5 = 1280    (垂直分辨率)
0xB6 = 0xA009  (视频接口配置)
0xDB = 0x0098
0xDE = 0x0003  (Lane配置)
0xB7 = 0x0302  (CFGR配置)
0xBA = 0xC45E  (PLL配置)
0xB8 = 0x0000
0xBB = 0x0007
0xB9 = 0x0001
延时150ms
```

### 阶段2: 唤醒屏幕
```
Sleep Out (0x11):
  0xB7 = 0x0302
  0xBC = 0x0001
  0xBF = 0x0011
  延时150ms

Display On (0x29):
  0xBC = 0x0001
  0xBF = 0x0029
  延时200ms
```

### 阶段3: ILI9881解锁
```
0xB7 = 0x0702
0xC0 = 0x0000
0xBC = 0x0004
0xBF = 0x98FF
写入数据: 0x0181

0xB7 = 0x0302
0xC0 = 0x0000
0xBC = 0x0002
0xBF = 0x0A22
延时10ms
```

### 阶段4: 启动BIST测试
```
0xB7 = 0x024B
0xEE = 0x0600
```

成功后屏幕应显示黑、白、红、绿、蓝循环的测试图案。

## 编译与刷机步骤

### 1. 清理并重新编译
```bash
make clean
make rhodesisland_epass_defconfig
make -j$(nproc)
```

### 2. 刷入NAND Flash
```bash
sudo python3 flash.py
```

脚本会自动：
1. 生成包含B0.1/LCD10配置的bootenv
2. 通过xfel引导临时u-boot
3. 等待DFU模式
4. 依次烧录uboot、boot、rootfs分区
5. 通知设备退出DFU并重启

### 3. 验证
- 串口控制台应输出SSD2828初始化日志
- 屏幕应显示BIST测试图案（彩色循环）
- 可通过UART0 (PE0/PE1, 115200)查看启动日志

## 注意事项

### 引脚冲突处理
1. **SPI1硬件控制器已禁用** - 避免与SSD2828 GPIO冲突
2. **MMC0已禁用** - PF口用于XR819 WiFi
3. **UART0保留** - PE0/PE1用于调试输出
4. **SPI0保留** - PC0-PC3用于NAND Flash

### 性能考虑
- F1C200s驱动800x1280屏幕刷新率约38 FPS
- 使用GPIO软件模拟SPI，初始化速度较慢但兼容性好
- Video BIST模式用于验证硬件连接，正常使用时需关闭

### 多设备支持
项目保留了原有设备配置（0.2-0.6、laowu、HSD、BOE等），通过`bootenv.txt`中的`device_rev`和`screen`变量切换。

## 故障排查

### SSD2828芯片ID读取失败
- 检查PA2 (RESET/TPX2)是否有外置上拉
- 确认PE7-10接线正确
- 验证PS0/PS1是否下拉（3线24位模式）

### 屏幕无显示
- 检查RGB数据线 (PD1-11, PD13-17)
- 验证控制信号 (PD18-21)
- 确认DEN信号存在（你提供的资料强调这是必需的）

### 刷机失败
- 确认USB连接正常
- 检查dfu-util是否安装
- 验证NAND Flash (MX35LF1GE) ID是否正确识别

## 关键技术细节

### SSD2828 vs ST7701 协议差异

**重要**：SSD2828和ST7701使用完全不同的SPI协议，不能混用！

| 特性 | ST7701 (原项目) | SSD2828 (B0.1) |
|------|----------------|----------------|
| **协议类型** | 9-bit SPI (1 DC + 8 data) | 24-bit 3-wire SPI |
| **命令格式** | `[DC:1][DATA:8]` | `[CMD_PREFIX:8][DATA:16]` |
| **写寄存器** | `DC=0, CMD` then `DC=1, DATA` | `0x700000\|REG` then `0x720000\|DATA` |
| **读寄存器** | 不支持 | `0x73` prefix + 16-bit readback |
| **驱动位置** | Linux内核 (`drivers/staging/shirogane`) | U-Boot (`board/sunxi/srgn_st7701.c`) |
| **初始化时机** | Linux启动阶段 | U-Boot启动阶段 |

**为什么SSD2828必须在U-Boot阶段初始化？**
1. 现有的`st7701initseq`驱动只支持9-bit协议，无法操作SSD2828
2. SSD2828需要在RGB视频信号开始前完成配置
3. U-Boot阶段的`srgn_st7701init`命令可以检测B0.1并调用专用初始化函数

### B0.1设备树简化说明

由于SSD2828初始化在U-Boot完成，Linux设备树中**不需要**包含：
- ❌ `st7701initseq`节点（协议不兼容）
- ❌ `srgn,panel-timing`属性（由U-Boot传递给内核）
- ❌ `init-sequence`序列（已在U-Boot执行）

Linux设备树只需：
- ✅ 启用`tcon0`和LCD引脚
- ✅ 配置`simple-panel`兼容字符串
- ✅ 保持RGB数据通路正常


## 屏幕初始化与 reset 引脚调整（2026-12）

- **复位引脚改为 PA2/TPX2**：`devicetree-B0.1.dts` 的 `rst-gpios` 由 PE4 改为
  `<&pio 0 2 GPIO_ACTIVE_HIGH>`。U-Boot `srgn_st7701init` 与内核 staging 驱动都从
  该属性取引脚，只此一处；PA1 仍留给 `vbat_sense`（GPADC1），不冲突。
- **U-Boot splash 初始化对齐内核**（`patch/uboot/0023-srgn-splash-panel-timing.patch`）：
  - 时序优先读 `/panel/display-timings/native-mode`，与内核 panel-simple 同源，
    `srgn,panel-timing` 仅作回退；同步极性由 `hsync-active/vsync-active` 推导，
    dclk 相位由 `pixelclk-active` 推导。
  - PLL3 按真实 `(M 1..16, N 1..127, div 4..127)` 搜索。旧代码固定 M=8 的 3MHz
    网格会为 76.26MHz 选出 N=178，寄存器 7 位截断成 49，实际 dclk 掉到 21.4MHz
    （16.8Hz），开机图闪烁；现在选 `N=89/M=7/div=4 = 76.2857MHz`（约 60.0Hz）。
  - DEBE 时钟优先取 `pll6/2 = 300MHz`，并补上 `REGBUFFCTL` autoload 关闭、
    一次性 commit、DISSIZE/LAYSIZE `-1` 编码和 DRAM QoS（`0x3000F000`）。
  - 在 TCON 节点写入 `srgn,live-dclk-hz`，供内核接手时恢复 dclk。
- **内核 live dclk 二次保险**（`patch/linux/0035-sun4i-live-splash-dclk.patch`）：
  live bind 时读 `srgn,live-dclk-hz` 并 `clk_set_rate(tcon->dclk, ...)`，避免时钟
  框架把 dclk 重新分频到 21.4MHz。
- **验证**：U-Boot 串口应看到 `SSD2828 ID 0x2828`、
  `pll3 ... (N=89 M=7) / 4 = 76285714 Hz, refresh 60.01 Hz`、
  `splash up, 800x1280`；ID 不对时先查 PA2 是否被占用、TPX2 是否真的连到 RST。
