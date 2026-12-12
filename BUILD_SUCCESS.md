# B0.1 + LCD10 固件编译成功

## 编译完成时间
2026-08-31 09:09

## 生成的镜像文件

所有镜像位于 `output/images/` 目录：

### NAND Flash刷机用
- **u-boot-sunxi-with-nand-spl.bin** (447K) - U-Boot with NAND SPL
- **boot.itb** (4.2M) - Kernel FIT image
- **rootfs_ubi.img** (15M) - UBIFS rootfs image

### SD卡刷机用（备用）
- **u-boot-sunxi-with-spl.bin** (427K) - U-Boot with SD SPL
- **bootfs.vfat** (8.0M) - VFAT boot partition
- **rootfs.ext4** (27M) - EXT4 rootfs container

### 设备树文件
- **devicetree-B0.1.dtb** (16K) - B0.1专用DTB
- **dtbs.itb** (183K) - 所有设备树overlay集合

## 刷机方法

### 方式1：使用flash.py（推荐）
```bash
sudo python3 flash.py
```

这会自动：
1. 通过xfel引导临时U-Boot
2. 进入DFU模式
3. 依次烧录uboot、boot、rootfs分区到NAND
4. 通知设备重启

### 方式2：手动DFU刷机
```bash
# 1. 进入DFU模式
xfel ddr
xfel write 0x80000000 .bootinfo.txt
xfel write 0x81700000 output/images/u-boot.bin
xfel exec 0x81700000

# 2. 等待DFU出现后烧录
dfu-util -d 1f3a:1010 -a uboot -D output/images/u-boot-sunxi-with-nand-spl.bin
dfu-util -d 1f3a:1010 -a boot -D output/images/boot.itb
dfu-util -d 1f3a:1010 -a rootfs -D output/images/rootfs_ubi.img
dfu-util -d 1f3a:1010 -a rootfs -e  # 退出DFU
```

## 关键修改内容

### 1. U-Boot SSD2828驱动
位置：`output/build/uboot-2020.07/board/sunxi/srgn_st7701.c`

添加了`ssd2828_init_b01()`函数，实现：
- GPIO bit-banged 24-bit 3-wire SPI协议
- PE7(CS), PE8(SDI), PE9(SCK), PE10(SDO), PE4(RST)
- 完整的SSD2828初始化序列（基于F1C-test.txt）
- Video BIST测试模式启动

### 2. 设备树配置
- **devicetree-B0.1.dts**: B0.1专用配置
- **epass_common.dtsi**: 禁用SPI1硬件控制器和MMC0

### 3. 刷机脚本
- **flash.py**: 改为NAND直接刷机，设备标识B0.1/LCD10

### 4. 环境配置
- **uEnv.txt**: device_rev=B0.1, screen=LCD10

## 预期行为

刷机成功后：
1. 串口输出SSD2828初始化日志：
   ```
   SSD2828: Initializing B0.1 LCD10 (800x1280)...
   SSD2828: Chip ID = 0x2828
   SSD2828: Configuring timing parameters...
   SSD2828: Sending Sleep Out...
   SSD2828: Sending Display On...
   SSD2828: Unlocking ILI9881...
   SSD2828: Starting Video BIST test mode...
   SSD2828: B0.1 LCD10 initialization complete!
   ```

2. 屏幕显示Video BIST测试图案（黑、白、红、绿、蓝循环切换）

3. UART0调试输出正常（PE0/PE1, 115200bps）

## 故障排查

### SSD2828芯片ID读取失败
- 检查PE4 (RESET)是否有外置上拉
- 确认PE7-10接线正确
- 验证PS0/PS1是否下拉（3线24位模式）

### 屏幕无显示
- 检查RGB数据线 (PD1-11, PD13-17)
- 验证控制信号 (PD18=PCLK, PD19=DEN, PD20=HSYNC, PD21=VSYNC)
- 确认DEN信号存在（必需）

### 刷机失败
- 确认USB连接正常
- 检查dfu-util是否安装: `dfu-util -l`
- 验证NAND Flash ID是否正确识别

## 技术细节

### SSD2828 vs ST7701协议差异
| 特性 | ST7701 | SSD2828 |
|------|--------|---------|
| 协议 | 9-bit SPI (1 DC + 8 data) | 24-bit 3-wire SPI |
| 写寄存器 | `DC=0,CMD` + `DC=1,DATA` | `0x700000\|REG` + `0x720000\|DATA` |
| 读寄存器 | 不支持 | `0x73` prefix + 16-bit read |
| 驱动位置 | Linux内核 | U-Boot阶段 |

### 为什么在U-Boot初始化？
1. 现有st7701initseq驱动只支持9-bit协议
2. SSD2828需要在RGB视频信号开始前配置完成
3. U-Boot阶段可以更早点亮屏幕

## 下一步

1. 刷入设备测试
2. 观察串口日志确认SSD2828初始化成功
3. 验证屏幕显示BIST测试图案
4. 后续可添加WiFi (XR819) 支持

---
生成时间: 2026-08-31 09:10
